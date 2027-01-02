#include "MultiplayerMan.h"

#include "AndroidStorage.h"
#include "ConsoleMan.h"
#include "DeterminismChecker.h"
#include "GameVersion.h"
#include "LuaMan.h"
#include "ModManifest.h"
#include "ModSync.h"
#include "NetConnection.h"
#include "NetCrypto.h"
#include "NetLog.h"
#include "NetPortMapper.h"
#include "NetProtocol.h"
#include "NetSocket.h"
#include "PresetMan.h"
#include "SettingsMan.h"
#include "Sha256.h"
#include "SimConfig.h"
#include "System.h"
#include "UInputMan.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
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
	constexpr int c_MaxHostAcceptsPerPoll = 32; //!< Per-Poll accept cap (flood starvation guard).
	constexpr int c_MaxUdpPacketsPerPoll = 64; //!< Per-Poll UDP receive cap on host/client input loops.
	constexpr uint64_t c_HostPostEndGraceUs = 3000000ULL; //!< Bounded post-End host service window while clients finish/close.
	constexpr uint64_t c_PostEndRebroadcastIntervalUs = 50000ULL; //!< Post-End cached bundle rebroadcast cadence.
	constexpr size_t c_PostEndRebroadcastWindow = 32; //!< Last cached bundles rebroadcast during post-End grace.

	uint64_t NowUs() {
		return NetProtocol::GetMonotonicTimeMicroseconds();
	}

	bool RandomNonZeroU32(uint32_t& outValue) {
		for (int attempt = 0; attempt < 8; ++attempt) {
			uint8_t bytes[4] = {0, 0, 0, 0};
			if (!NetCrypto::RandomBytes(bytes, sizeof(bytes))) {
				return false;
			}
			uint32_t value = 0;
			std::memcpy(&value, bytes, sizeof(value));
			if (value != 0) {
				outValue = value;
				return true;
			}
		}
		return false;
	}

	bool RandomNonZeroU64(uint64_t& outValue) {
		for (int attempt = 0; attempt < 8; ++attempt) {
			uint8_t bytes[8] = {0, 0, 0, 0, 0, 0, 0, 0};
			if (!NetCrypto::RandomBytes(bytes, sizeof(bytes))) {
				return false;
			}
			uint64_t value = 0;
			std::memcpy(&value, bytes, sizeof(value));
			if (value != 0) {
				outValue = value;
				return true;
			}
		}
		return false;
	}

	// Bounded per-source coalescing for handshake_quota log lines (N2): at most one line per source
	// address per window; fixed table with oldest-entry eviction and a mutex like the NetConnection
	// auth rate table.
	constexpr size_t c_QuotaLogTableEntries = 16;
	constexpr uint64_t c_QuotaLogWindowUs = 5000000ULL; //!< 5 s per-source quota log window.
	struct QuotaLogEntry {
		uint32_t Address = 0;
		uint64_t LastLogUs = 0;
		bool Used = false;
	};
	struct QuotaLogState {
		std::mutex Mutex;
		std::array<QuotaLogEntry, c_QuotaLogTableEntries> Entries{};
	};

	QuotaLogState& GetQuotaLogState() {
		static QuotaLogState state;
		return state;
	}

	bool ShouldLogHandshakeQuota(uint32_t addressNetworkOrder, uint64_t nowUs) {
		QuotaLogState& state = GetQuotaLogState();
		std::lock_guard<std::mutex> lock(state.Mutex);
		for (size_t index = 0; index < state.Entries.size(); ++index) {
			QuotaLogEntry& entry = state.Entries[index];
			if (!entry.Used) {
				entry.Address = addressNetworkOrder;
				entry.LastLogUs = nowUs;
				entry.Used = true;
				return true;
			}
			if (entry.Address == addressNetworkOrder) {
				if (nowUs >= entry.LastLogUs && nowUs - entry.LastLogUs < c_QuotaLogWindowUs) {
					return false;
				}
				entry.LastLogUs = nowUs;
				return true;
			}
		}
		size_t oldestIndex = 0;
		for (size_t index = 1; index < state.Entries.size(); ++index) {
			if (state.Entries[index].LastLogUs < state.Entries[oldestIndex].LastLogUs) {
				oldestIndex = index;
			}
		}
		state.Entries[oldestIndex].Address = addressNetworkOrder;
		state.Entries[oldestIndex].LastLogUs = nowUs;
		return true;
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

	void NetMessage(const std::string& message) {
		std::cerr << "NET: " << message << std::endl;
		RTE::NetLog::Instance().Log(0, "net_message", "detail=" + RTE::NetLog::SanitizeValue(message, 200));
	}

	uint32_t BundleCacheBytes(const NetProtocol::InputBundle& bundle) {
		return static_cast<uint32_t>(NetProtocol::c_InputBundleHeaderBytes + static_cast<size_t>(NetProtocol::GetInputBundleFrameCount(bundle)) * PlayerInputFrame::c_SerializedSize);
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
			case NetProtocol::HandshakeRejectReason::EncryptionRequired:
				return LobbyFailureReason::EncryptionRequired;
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

	std::string DigestHex(const NetProtocol::ModManifestDigest& digest) {
		return Sha256::ToHex(digest);
	}

	std::string ShortHexText(const std::string& hex, size_t maxChars = 16) {
		if (hex.size() <= maxChars) {
			return hex;
		}
		return hex.substr(0, maxChars) + "..";
	}

	size_t CountAcceptedModules(const std::vector<bool>& accepted) {
		size_t count = 0;
		for (const bool value: accepted) {
			if (value) {
				++count;
			}
		}
		return count;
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
			NetProtocol::TokenBucketRateLimiter InputUdpLimiter{NetProtocol::c_InputUdpRateBurst, NetProtocol::c_InputUdpRatePerSecond};
			NetProtocol::TokenBucketRateLimiter NackLimiter{NetProtocol::c_NackRateBurst, NetProtocol::c_NackRatePerSecond};
			NetProtocol::TokenBucketRateLimiter OrderRequestLimiter{NetProtocol::c_OrderRequestRateBurst, NetProtocol::c_OrderRequestRatePerSecond};
			uint32_t LastOrderRequestSequence = 0;
			bool LoggedRateLimit = false;
			// Phase 8 pending mod-sync negotiation state (connection kept in Handshaking on ModMismatch).
			bool ModSyncPending = false;
			bool ModSyncMismatchRecorded = false;
			bool ModSyncOfferSent = false;
			bool ModSyncClientManifestReceived = false;
			bool ModSyncAccepted = false;
			bool ModSyncCompleteReceived = false;
			uint32_t ModSyncSessionId = 0;
			uint32_t ModSyncOfferId = 0;
			std::vector<NetProtocol::ModSyncOfferModule> ModSyncOfferModules;
			std::map<std::string, std::vector<NetProtocol::ModSyncFileEntry>> ModSyncOfferFiles;
			std::vector<bool> ModSyncAcceptedModules;
			std::vector<bool> ModSyncConsentNeeded;
			std::vector<bool> ModSyncConsentReceived;
			std::vector<bool> ModSyncConsentAllowed;
			std::vector<bool> ModSyncDeclinedModules;
			std::vector<bool> ModSyncFilesSent;
			std::vector<uint32_t> ModSyncFilesNextIndex;
			size_t ModSyncPreviewNextModule = 0;
			uint64_t ModSyncLastFileListSentUs = 0;
			uint32_t ModSyncFilesVerified = 0;
			uint64_t ModSyncBytesVerified = 0;
			uint32_t ModSyncTotalFiles = 0;
			uint64_t ModSyncTotalBytes = 0;
			std::set<std::string> ModSyncVerifiedPaths;
			// Host duplicate-chunk cache: retries of the same request return the identical cached chunk.
			bool ModSyncLastChunkValid = false;
			uint32_t ModSyncLastChunkSession = 0;
			std::string ModSyncLastChunkModule;
			std::string ModSyncLastChunkPath;
			uint64_t ModSyncLastChunkOffset = 0;
			uint32_t ModSyncLastChunkLength = 0;
			std::vector<uint8_t> ModSyncLastChunkBytes;
			Sha256::Digest ModSyncLastChunkHash{};
			uint64_t ModSyncLastActivityUs = 0;
			NetProtocol::TokenBucketRateLimiter ModSyncChunkLimiter{NetProtocol::c_ModSyncChunkRateBurst, NetProtocol::c_ModSyncChunkRatePerSecond};
			NetProtocol::TokenBucketRateLimiter ModSyncControlLimiter{NetProtocol::c_ModSyncControlRateBurst, NetProtocol::c_ModSyncControlRatePerSecond};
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

		std::vector<HostPeer> Clients;
		std::map<uint32_t, PendingTick> PendingByTick;
		std::map<uint32_t, NetProtocol::InputBundle> HostReadyBundles;
		std::map<uint32_t, NetProtocol::InputBundle> RebroadcastBundles; //!< Bounded NACK/recovery cache (<=120 ticks / <=100 KiB).
		size_t RebroadcastCacheBytes = 0;
		uint64_t LastRebroadcastUs = 0;
		uint32_t NextHostBundleTick = 0;

		// Phase 7 tick-barriered orders / deterministic AI takeover.
		struct PendingOrder {
			bool IsSlotControl = false;
			uint32_t Sequence = 0;
			uint32_t EffectiveTick = 0;
			uint8_t Slot = 0;
			uint8_t Mode = 0; //!< SlotControlMode or MatchControlAction.
			uint8_t Reason = 0;
			uint16_t AckMask = 0; //!< Remote peer slots that acknowledged.
			uint16_t RequiredMask = 0; //!< Remote peer slots that must acknowledge.
			uint64_t IssuedUs = 0;
			bool TimeoutLogged = false;
		};
		std::vector<PendingOrder> HostPendingOrders;
		struct ClientPendingOrder {
			bool IsSlotControl = false;
			uint32_t Sequence = 0;
			uint32_t EffectiveTick = 0;
			uint8_t Slot = 0;
			uint8_t Mode = 0;
		};
		std::vector<ClientPendingOrder> ClientPendingOrders;
		std::set<uint32_t> SeenHostOrders; //!< Bounded idempotency history (UI log/orders).
		uint32_t NextOrderSequence = 1;
		uint32_t NextClientRequestSequence = 1;
		uint16_t AiControlledMask = 0;
		uint16_t SurrenderedMask = 0;
		bool Paused = false;
		uint8_t PauseSourceSlot = 0;
		uint32_t PauseEffectiveTick = 0;
		bool MatchEnded = false;
		uint32_t EndEffectiveTick = 0;
		uint16_t HostGracePendingMask = 0;
		uint32_t GraceTakeovers = 0;
		uint32_t NackRequests = 0;
		uint32_t NackRetransmits = 0;
		uint32_t RateLimitedMessages = 0;
		uint64_t LastClientNackUs = 0;
		NetProtocol::TokenBucketRateLimiter ClientNackLimiter{NetProtocol::c_NackRateBurst, NetProtocol::c_NackRatePerSecond};
		NetProtocol::TokenBucketRateLimiter ClientOrderRequestLimiter{NetProtocol::c_OrderRequestRateBurst, NetProtocol::c_OrderRequestRatePerSecond};

		// Phase 7 input log recording/replay state.
		std::string InputLogPath;
		std::ofstream InputLogFile;
		std::vector<uint8_t> InputLogPending;
		bool InputLogRecording = false;
		bool InputLogFailed = false;
		uint32_t InputLogRecords = 0;
		uint64_t InputLogBytes = 0;
		uint32_t InputLogTicks = 0;
		bool ReplayActive = false;
		bool ReplayMismatch = false;
		bool ReplayFinished = false;
		std::string ReplayError;
		std::map<uint32_t, NetProtocol::InputBundle> ReplayBundles;
		std::map<uint32_t, uint64_t> ReplayExpectedChecksums;
		std::vector<ClientPendingOrder> ReplaySlotOrders;
		bool ReplayHasEndRecord = false;
		NetProtocol::InputLogEndRecord ReplayEndRecord;
		uint32_t ReplayLastBundleTick = 0;
		bool ReplayHasBundle = false;
		uint64_t ReplayFinalHashChecked = 0;
		bool ReplayFinalHashMatched = false;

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
		uint64_t HostRttWaitStartUs = 0; //!< Bounded start-time RTT sample wait window start (0 = not waiting).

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
		// Phase 9: host/client password lives only in Config.Password (in-memory; never logged/persisted/argv).
		std::unique_ptr<NetPortMapper> PortMapper; //!< Optional best-effort UPnP/NAT-PMP mapper (host only).
		bool PortMapperMapped = false;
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

		// Phase 8 manifest / verified mod sync state.
		bool LocalManifestReady = false;
		bool LocalManifestFailed = false; //!< Latched failure (never exposes a zero digest as ready).
		ModManifest::Manifest LocalManifest;
		std::string LocalManifestHex;
		std::string LocalManifestError;
		bool HostModSyncEnabled = false;
		uint32_t ModMismatchCount = 0;
		std::string ModMismatchDetail;
		std::vector<std::string> ModMismatchLines;
		std::string SyncModsRoot;
		struct ClientSyncModule {
			NetProtocol::ModSyncOfferModule Offer;
			bool OverwriteNeeded = false;
			bool Accepted = false;
			bool Decided = false;
			bool OverwriteConsent = false;
			bool Declined = false;
			bool FilesReceived = false;
			bool Prepared = false;
			bool Installed = false;
			bool PreviewReceived = false;
			bool PreviewComplete = false;
			std::vector<NetProtocol::ModSyncFileEntry> Files;
			std::vector<NetProtocol::ModSyncFileEntry> PreviewFiles; //!< Bounded pre-consent file list preview.
		};
		ModSyncState SyncState = ModSyncState::Idle;
		bool SyncIsHost = false;
		uint32_t SyncSessionId = 0;
		uint32_t SyncOfferId = 0;
		uint32_t SyncRequestId = 1;
		NetProtocol::ModManifestDigest SyncHostManifestDigest{};
		NetProtocol::ModManifestDigest SyncClientManifestDigest{};
		std::vector<ClientSyncModule> SyncModules;
		ModSync::ClientStaging SyncStaging;
		bool SyncStagingBegun = false;
		uint64_t SyncLastActivityUs = 0;
		uint64_t SyncAwaitingChunkSentUs = 0;
		uint64_t SyncResultDeadlineUs = 0;
		uint32_t SyncFilesTotal = 0;
		uint32_t SyncFilesCompleted = 0;
		uint64_t SyncBytesTotal = 0;
		uint64_t SyncBytesCompleted = 0;
		uint32_t SyncFilesVerified = 0;
		uint64_t SyncBytesVerified = 0;
		std::string SyncStatusText;
		std::string SyncErrorDetail;
		bool SyncRestartRequired = false;
		bool SyncWaitingForResult = false;
		size_t SyncCurrentModuleIndex = 0;
		size_t SyncCurrentFileIndex = 0;
		uint64_t SyncCurrentFileOffset = 0;
		bool SyncAwaitingChunk = false;
		uint64_t SyncAwaitingChunkOffset = 0;
		uint32_t SyncAwaitingChunkLength = 0;
		// Last applied chunk (duplicate retry tolerance; still rejects mismatched hash/offset).
		bool SyncLastChunkValid = false;
		uint32_t SyncLastChunkSession = 0;
		std::string SyncLastChunkModule;
		std::string SyncLastChunkPath;
		uint64_t SyncLastChunkOffset = 0;
		uint32_t SyncLastChunkLength = 0;
		Sha256::Digest SyncLastChunkHash{};
		NetProtocol::TokenBucketRateLimiter SyncControlLimiter{NetProtocol::c_ModSyncControlRateBurst, NetProtocol::c_ModSyncControlRatePerSecond};
		std::vector<std::string> SyncInstalledModules;

		// Errors/status counters.
		bool FatalError = false;
		bool HostLost = false;
		std::string ErrorDetail;
		uint32_t BundlesSent = 0;
		uint32_t BundlesReceived = 0;
		uint32_t BundlesRejected = 0;
		uint64_t BytesSent = 0;
		uint64_t BytesReceived = 0;
		uint32_t MaxUdpPacketBytesSent = 0; //!< Observed largest UDP input-lane datagram sent (host metrics).
		uint32_t MaxBundlePayloadBytesSent = 0; //!< Observed largest input bundle payload sent (host metrics).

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

		void StopPortMapper() {
			if (PortMapper) {
				PortMapper->Stop();
				PortMapper.reset();
			}
			PortMapperMapped = false;
		}

		void CloseAll() {
			StopPortMapper();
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
			NetCrypto::WipeString(Config.Password);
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
			StopInputLogRecordingInternal();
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
			ResetClientSync();
			ClearModMismatchLines();
			HostModSyncEnabled = false;
			LocalManifestReady = false;
			LocalManifestFailed = false;
			ModSync::SweepStaleStaging(System::GetWorkingDirectory() + System::GetModDirectory());
			UpdateMulticastLock();
		}

		// ---------------- Phase 8 manifest / verified mod sync helpers ----------------

		void UpdateSyncModsRoot() {
			if (SyncModsRoot.empty()) {
				SyncModsRoot = System::GetWorkingDirectory() + System::GetModDirectory();
			}
		}

		void ClearModMismatchLines() {
			ModMismatchCount = 0;
			ModMismatchDetail.clear();
			ModMismatchLines.clear();
		}

		void RecordModMismatchLine(const std::string& line) {
			++ModMismatchCount;
			if (ModMismatchLines.size() >= 8) {
				ModMismatchLines.erase(ModMismatchLines.begin());
			}
			ModMismatchLines.push_back(line);
			ModMismatchDetail.clear();
			for (const std::string& entry: ModMismatchLines) {
				if (!ModMismatchDetail.empty()) {
					ModMismatchDetail += "\n";
				}
				ModMismatchDetail += entry;
			}
			RTE::NetLog::Instance().LogFields(0, "mod_mismatch", {{"detail", line}});
		}

		void EnsureLocalManifest(bool forceRecompute, bool reload = false) {
			if ((LocalManifestReady || LocalManifestFailed) && !forceRecompute && !reload) {
				return;
			}
			ModManifest::Manifest manifest;
			std::string error;
			if (!ModManifest::ComputeActiveManifest(manifest, error, forceRecompute)) {
				LocalManifest = ModManifest::Manifest();
				LocalManifest.Digest.fill(0);
				LocalManifestHex.clear(); // Never present a zero digest as a valid manifest.
				LocalManifestError = error.empty() ? "manifest computation failed" : error;
				LocalManifestReady = false;
				LocalManifestFailed = true;
				RTE::NetLog::Instance().LogFields(0, "manifest_error", {{"detail", LocalManifestError}});
				return;
			}
			LocalManifest = std::move(manifest);
			LocalManifestHex = Sha256::ToHex(LocalManifest.Digest);
			LocalManifestError.clear();
			LocalManifestReady = true;
			LocalManifestFailed = false;
			RTE::NetLog::Instance().LogFields(0, "mod_manifest", {{"modules", std::to_string(LocalManifest.Modules.size())}, {"digest", ShortHexText(LocalManifestHex, 16)}});
		}

		NetProtocol::ModManifestResponseMessage BuildLocalManifestResponse(uint32_t requestId) {
			EnsureLocalManifest(false);
			NetProtocol::ModManifestResponseMessage response;
			if (!LocalManifestReady || LocalManifestFailed) {
				response.Magic = 0; // Encode fails closed rather than transmitting a zero placeholder digest.
				return response;
			}
			response.RequestId = requestId;
			response.ManifestVersion = LocalManifest.Version;
			response.OverallDigest = LocalManifest.Digest;
			const std::vector<ModManifest::ModuleSummary> summaries = ModManifest::Summarize(LocalManifest);
			const size_t limit = std::min(summaries.size(), NetProtocol::c_MaxManifestResponseModules);
			if (summaries.size() > limit) {
				response.Flags |= 0x01;
			}
			response.Modules.reserve(limit);
			for (size_t index = 0; index < limit; ++index) {
				const ModManifest::ModuleSummary& summary = summaries[index];
				NetProtocol::ModManifestModuleSummary module;
				module.Kind = summary.Kind == ModManifest::ModuleKind::Official ? NetProtocol::c_ModSyncKindOfficial : NetProtocol::c_ModSyncKindUser;
				module.Name = summary.Name;
				module.Digest = summary.Digest;
				module.FileCount = summary.FileCount;
				module.TotalBytes = summary.TotalBytes;
				response.Modules.push_back(std::move(module));
			}
			return response;
		}

		ModManifest::Manifest MakeManifestView(const NetProtocol::ModManifestResponseMessage& message) {
			ModManifest::Manifest view;
			view.Version = message.ManifestVersion;
			view.Digest = message.OverallDigest;
			view.Modules.reserve(message.Modules.size());
			for (const NetProtocol::ModManifestModuleSummary& summary: message.Modules) {
				ModManifest::ModuleRecord module;
				module.Name = summary.Name;
				module.Kind = summary.Kind == NetProtocol::c_ModSyncKindOfficial ? ModManifest::ModuleKind::Official : ModManifest::ModuleKind::User;
				module.Digest = summary.Digest;
				module.TotalBytes = summary.TotalBytes;
				module.Files.reserve(summary.FileCount > 0 && summary.FileCount <= 4 ? summary.FileCount : 0);
				// File-level details are intentionally absent in the summary; Diff reports module-level changes.
				view.Modules.push_back(std::move(module));
			}
			return view;
		}

		void ResetClientSync() {
			if (SyncStagingBegun) {
				SyncStaging.Cleanup();
				SyncStagingBegun = false;
			}
			SyncState = ModSyncState::Idle;
			SyncIsHost = false;
			SyncSessionId = 0;
			SyncOfferId = 0;
			SyncHostManifestDigest.fill(0);
			SyncClientManifestDigest.fill(0);
			SyncModules.clear();
			SyncFilesTotal = 0;
			SyncFilesCompleted = 0;
			SyncBytesTotal = 0;
			SyncBytesCompleted = 0;
			SyncFilesVerified = 0;
			SyncBytesVerified = 0;
			SyncStatusText.clear();
			SyncErrorDetail.clear();
			SyncRestartRequired = false;
			SyncWaitingForResult = false;
			SyncCurrentModuleIndex = 0;
			SyncCurrentFileIndex = 0;
			SyncCurrentFileOffset = 0;
			SyncAwaitingChunk = false;
			SyncAwaitingChunkOffset = 0;
			SyncAwaitingChunkLength = 0;
			SyncAwaitingChunkSentUs = 0;
			SyncResultDeadlineUs = 0;
			SyncLastActivityUs = 0;
			SyncLastChunkValid = false;
			SyncLastChunkSession = 0;
			SyncLastChunkModule.clear();
			SyncLastChunkPath.clear();
			SyncLastChunkOffset = 0;
			SyncLastChunkLength = 0;
			SyncLastChunkHash.fill(0);
			SyncControlLimiter = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_ModSyncControlRateBurst, NetProtocol::c_ModSyncControlRatePerSecond);
			SyncInstalledModules.clear();
		}

		bool IsClientModSyncActive() const {
			return SyncState == ModSyncState::WaitingForOffer || SyncState == ModSyncState::OfferPending || SyncState == ModSyncState::Transferring || SyncState == ModSyncState::Installing;
		}

		bool IsClientModSyncTerminal() const {
			return SyncState == ModSyncState::Declined || SyncState == ModSyncState::CompletedRestartRequired || SyncState == ModSyncState::Failed;
		}

		bool AllClientPreviewsComplete() const {
			if (SyncModules.empty()) {
				return false;
			}
			for (const ClientSyncModule& module: SyncModules) {
				if (!module.PreviewComplete) {
					return false;
				}
			}
			return true;
		}

		bool ClientAwaitingConsentDecision() const {
			return SyncState == ModSyncState::OfferPending && AllClientPreviewsComplete();
		}

		void TouchClientSync(uint64_t nowUs) {
			SyncLastActivityUs = nowUs;
			if (ClientConnection && !ClientConnection->IsEstablished()) {
				// Prompt completion of the preview list hands off to the consent/decision window instead of
				// the 30 s idle window so the user can read the preview before Accept/Decline.
				if (ClientAwaitingConsentDecision()) {
					ClientConnection->ExtendHandshakeTimeout(NetProtocol::c_ModSyncConsentTimeoutMs + 5000);
				} else {
					ClientConnection->ExtendHandshakeTimeout(NetProtocol::c_ModSyncIdleTimeoutMs + 5000);
				}
			}
		}

		bool HostAwaitingConsentDecision(const HostPeer& peer) const {
			return peer.ModSyncPending && peer.ModSyncOfferSent && !peer.ModSyncAccepted && !peer.ModSyncCompleteReceived && !peer.ModSyncOfferModules.empty() && peer.ModSyncPreviewNextModule >= peer.ModSyncOfferModules.size();
		}

		void TouchHostPeerSync(HostPeer& peer, uint64_t nowUs) {
			peer.ModSyncLastActivityUs = nowUs;
			if (peer.Conn && !peer.Conn->IsEstablished()) {
				if (HostAwaitingConsentDecision(peer)) {
					peer.Conn->ExtendHandshakeTimeout(NetProtocol::c_ModSyncConsentTimeoutMs + 5000);
				} else {
					peer.Conn->ExtendHandshakeTimeout(NetProtocol::c_ModSyncIdleTimeoutMs + 5000);
				}
			}
		}

		void ClearHostPeerSyncOfferState(HostPeer& peer) {
			peer.ModSyncOfferSent = false;
			peer.ModSyncClientManifestReceived = false;
			peer.ModSyncAccepted = false;
			peer.ModSyncCompleteReceived = false;
			peer.ModSyncOfferModules.clear();
			peer.ModSyncOfferFiles.clear();
			peer.ModSyncAcceptedModules.clear();
			peer.ModSyncConsentNeeded.clear();
			peer.ModSyncConsentReceived.clear();
			peer.ModSyncConsentAllowed.clear();
			peer.ModSyncDeclinedModules.clear();
			peer.ModSyncFilesSent.clear();
			peer.ModSyncFilesNextIndex.clear();
			peer.ModSyncFilesVerified = 0;
			peer.ModSyncBytesVerified = 0;
			peer.ModSyncTotalFiles = 0;
			peer.ModSyncTotalBytes = 0;
			peer.ModSyncVerifiedPaths.clear();
			peer.ModSyncPreviewNextModule = 0;
			peer.ModSyncLastFileListSentUs = 0;
			peer.ModSyncOfferId = 0;
			peer.ModSyncLastChunkValid = false;
			peer.ModSyncLastChunkSession = 0;
			peer.ModSyncLastChunkModule.clear();
			peer.ModSyncLastChunkPath.clear();
			peer.ModSyncLastChunkOffset = 0;
			peer.ModSyncLastChunkLength = 0;
			peer.ModSyncLastChunkBytes.clear();
			peer.ModSyncLastChunkHash.fill(0);
		}

		void ResetHostPeerSyncAll(HostPeer& peer) {
			ClearHostPeerSyncOfferState(peer);
			peer.ModSyncPending = false;
			peer.ModSyncMismatchRecorded = false;
			peer.ModSyncSessionId = 0;
			peer.ModSyncLastActivityUs = 0;
		}

		void SendHostModSyncError(HostPeer& peer, NetProtocol::ModSyncErrorCode code, const std::string& detail) {
			if (!peer.Conn) {
				return;
			}
			NetProtocol::ModSyncErrorMessage error;
			error.SessionId = peer.ModSyncSessionId;
			error.Code = code;
			error.Detail = detail;
			std::vector<uint8_t> payload;
			if (NetProtocol::EncodeModSyncErrorPayload(error, payload)) {
				peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModSyncError), payload);
			}
		}

		void AbortHostPeerModSync(HostPeer& peer, NetProtocol::ModSyncErrorCode code, const std::string& detail, uint64_t nowUs) {
			SendHostModSyncError(peer, code, detail);
			RecordModMismatchLine("slot " + FormatSlot(peer.Slot) + " mod sync failed: " + NetProtocol::ModSyncErrorCodeName(code) + (detail.empty() ? std::string() : (" " + detail)));
			RTE::NetLog::Instance().LogFields(0, "mod_sync_abort", {{"slot", std::to_string(peer.Slot)}, {"code", NetProtocol::ModSyncErrorCodeName(code)}, {"detail", detail}});
			peer.ModSyncLastActivityUs = nowUs;
			if (peer.Conn) {
				peer.Conn->RequestDisconnect(0, "mod sync ended");
			}
			peer.RemoveRequested = true;
		}

		void HostInitPendingModSync(HostPeer& peer, uint64_t nowUs) {
			if (Config.RequireEncryption || !Config.Password.empty()) {
				// H2 fail-closed defense in depth: secure hosts never begin plaintext mod-sync negotiation.
				RTE::NetLog::Instance().LogFields(0, "mod_sync_blocked", {{"slot", std::to_string(peer.Slot)}, {"reason", "secure_mode"}});
				peer.RemoveRequested = true;
				if (peer.Conn) {
					peer.Conn->RequestDisconnect(0, "mod sync unavailable in secure mode");
				}
				return;
			}
			size_t pendingReservations = 0;
			for (const HostPeer& other: Clients) {
				if (&other != &peer && other.ModSyncPending) {
					++pendingReservations;
				}
			}
			if (pendingReservations >= NetProtocol::c_MaxPendingModSyncReservations) {
				RecordModMismatchLine("slot " + FormatSlot(peer.Slot) + " mod sync deferred: too many concurrent pending sync reservations");
				RTE::NetLog::Instance().LogFields(0, "mod_sync_blocked", {{"slot", std::to_string(peer.Slot)}, {"reason", "pending_cap"}});
				peer.RemoveRequested = true;
				if (peer.Conn) {
					peer.Conn->RequestDisconnect(0, "mod sync capacity exceeded");
				}
				return;
			}
			UpdateSyncModsRoot();
			ClearHostPeerSyncOfferState(peer);
			peer.ModSyncPending = true;
			peer.ModSyncChunkLimiter = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_ModSyncChunkRateBurst, NetProtocol::c_ModSyncChunkRatePerSecond);
			peer.ModSyncControlLimiter = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_ModSyncControlRateBurst, NetProtocol::c_ModSyncControlRatePerSecond);
			// CSPRNG non-zero sync session id (unguessable; avoids stale client staging dir reuse).
			if (!RandomNonZeroU32(peer.ModSyncSessionId)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "random source failed", nowUs);
				return;
			}
			peer.ModSyncLastActivityUs = nowUs;
			if (peer.Conn) {
				peer.Conn->ExtendHandshakeTimeout(NetProtocol::c_ModSyncHandshakeTimeoutMs);
			}
			NetProtocol::ModManifestRequestMessage request;
			request.RequestId = 1;
			request.Flags = 0;
			std::vector<uint8_t> payload;
			if (peer.Conn && NetProtocol::EncodeModManifestRequestPayload(request, payload)) {
				peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModManifestRequest), payload);
			}
			NetProtocol::ModManifestDigest clientDigest{};
			if (peer.Conn) {
				clientDigest = peer.Conn->GetRemoteManifestDigest();
			}
			RecordModMismatchLine("slot " + FormatSlot(peer.Slot) + " manifest mismatch (client " + ShortHexText(DigestHex(clientDigest), 12) + " host " + ShortHexText(LocalManifestHex, 12) + "); requesting manifest for opt-in sync");
			RTE::NetLog::Instance().LogFields(0, "mod_sync_pending", {{"slot", std::to_string(peer.Slot)}, {"session", std::to_string(peer.ModSyncSessionId)}});
		}

		bool HostSendModManifestResponse(HostPeer& peer, uint32_t requestId) {
			if (!peer.Conn) {
				RTE::NetLog::Instance().LogFields(0, "manifest_response_error", {{"slot", std::to_string(peer.Slot)}, {"stage", "no_connection"}});
				return false;
			}
			EnsureLocalManifest(false);
			if (!LocalManifestReady || LocalManifestFailed) {
				RTE::NetLog::Instance().LogFields(0, "manifest_response_error", {{"slot", std::to_string(peer.Slot)}, {"stage", "local_manifest_unavailable"}, {"detail", LocalManifestError}});
				return false;
			}
			const NetProtocol::ModManifestResponseMessage response = BuildLocalManifestResponse(requestId);
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeModManifestResponsePayload(response, payload)) {
				RTE::NetLog::Instance().LogFields(0, "manifest_response_error", {{"slot", std::to_string(peer.Slot)}, {"stage", "encode"}});
				return false;
			}
			if (!peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModManifestResponse), payload)) {
				RTE::NetLog::Instance().LogFields(0, "manifest_response_error", {{"slot", std::to_string(peer.Slot)}, {"stage", "send"}});
				return false;
			}
			return true;
		}

		bool HostSendNextModuleFileList(HostPeer& peer, size_t moduleIndex, uint64_t nowUs) {
			if (moduleIndex >= peer.ModSyncOfferModules.size() || moduleIndex >= peer.ModSyncFilesNextIndex.size()) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "invalid module index", nowUs);
				return false;
			}
			const std::string moduleName = peer.ModSyncOfferModules[moduleIndex].Name;
			const auto filesIt = peer.ModSyncOfferFiles.find(moduleName);
			if (filesIt == peer.ModSyncOfferFiles.end() || filesIt->second.empty() || filesIt->second.size() > NetProtocol::c_MaxSyncFilesPerModule) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "offered file list missing", nowUs);
				return false;
			}
			const std::vector<NetProtocol::ModSyncFileEntry>& files = filesIt->second;
			const uint32_t total = static_cast<uint32_t>(files.size());
			const uint32_t index = peer.ModSyncFilesNextIndex[moduleIndex];
			if (index >= total) {
				peer.ModSyncFilesSent[moduleIndex] = true;
				return true;
			}
			// Send one bounded file-list message per pump so the client's inbound queue (64 KiB) and
			// memory stay bounded even for modules with thousands of files.
			uint32_t chunkSize = std::min<uint32_t>(static_cast<uint32_t>(NetProtocol::c_MaxSyncFilesPerListMessage), total - index);
			bool sentChunk = false;
			while (chunkSize >= 1) {
				NetProtocol::ModSyncModuleFilesMessage message;
				message.SessionId = peer.ModSyncSessionId;
				message.ModuleName = moduleName;
				message.StartIndex = index;
				message.TotalCount = total;
				message.Files.assign(files.begin() + static_cast<std::ptrdiff_t>(index), files.begin() + static_cast<std::ptrdiff_t>(index + chunkSize));
				std::vector<uint8_t> payload;
				if (NetProtocol::EncodeModSyncModuleFilesPayload(message, payload)) {
					if (peer.Conn && peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModSyncModuleFiles), payload)) {
						sentChunk = true;
						peer.ModSyncLastFileListSentUs = nowUs;
						peer.ModSyncFilesNextIndex[moduleIndex] = index + chunkSize;
						if (peer.ModSyncFilesNextIndex[moduleIndex] >= total) {
							peer.ModSyncFilesSent[moduleIndex] = true;
						}
						break;
					}
					AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "failed to send module file list", nowUs);
					return false;
				}
				--chunkSize;
			}
			if (!sentChunk) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::LimitsExceeded, "module file list cannot be encoded", nowUs);
				return false;
			}
			TouchHostPeerSync(peer, nowUs);
			if (peer.ModSyncFilesSent[moduleIndex]) {
				RTE::NetLog::Instance().LogFields(0, "mod_sync_files", {{"slot", std::to_string(peer.Slot)}, {"module", moduleName}, {"files", std::to_string(total)}});
			}
			return true;
		}

		bool HostSendNextModulePreview(HostPeer& peer, uint64_t nowUs) {
			if (peer.ModSyncPreviewNextModule >= peer.ModSyncOfferModules.size()) {
				return true;
			}
			const size_t moduleIndex = peer.ModSyncPreviewNextModule;
			const std::string moduleName = peer.ModSyncOfferModules[moduleIndex].Name;
			const auto filesIt = peer.ModSyncOfferFiles.find(moduleName);
			if (filesIt == peer.ModSyncOfferFiles.end() || filesIt->second.empty()) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "preview file list missing", nowUs);
				return false;
			}
			const std::vector<NetProtocol::ModSyncFileEntry>& files = filesIt->second;
			size_t previewCount = std::min<size_t>(files.size(), NetProtocol::c_MaxSyncModulePreviewEntries);
			NetProtocol::ModSyncModuleFilesMessage message;
			message.SessionId = peer.ModSyncSessionId;
			message.ModuleName = moduleName;
			message.StartIndex = 0;
			message.TotalCount = static_cast<uint32_t>(files.size());
			message.Flags = 0x01; // Pre-consent preview (no file contents; consent UI display only).
			bool sentPreview = false;
			while (previewCount >= 1) {
				message.Files.assign(files.begin(), files.begin() + static_cast<std::ptrdiff_t>(previewCount));
				std::vector<uint8_t> payload;
				if (NetProtocol::EncodeModSyncModuleFilesPayload(message, payload)) {
					if (!peer.Conn || !peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModSyncModuleFiles), payload)) {
						AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "failed to send module file preview", nowUs);
						return false;
					}
					sentPreview = true;
					break;
				}
				--previewCount;
			}
			if (!sentPreview) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::LimitsExceeded, "module file preview cannot be encoded", nowUs);
				return false;
			}
			++peer.ModSyncPreviewNextModule;
			TouchHostPeerSync(peer, nowUs);
			return true;
		}

		void HostTryStartModuleFiles(HostPeer& peer, uint64_t nowUs) {
			if (!peer.ModSyncAccepted || peer.ModSyncCompleteReceived || !peer.ModSyncOfferSent) {
				return;
			}
			const size_t moduleCount = peer.ModSyncOfferModules.size();
			size_t acceptedCount = 0;
			size_t unresolvedConsent = 0;
			for (size_t index = 0; index < moduleCount; ++index) {
				if (!peer.ModSyncAcceptedModules[index]) {
					continue;
				}
				if (peer.ModSyncConsentNeeded[index]) {
					if (!peer.ModSyncConsentReceived[index]) {
						++unresolvedConsent;
						continue;
					}
					if (!peer.ModSyncConsentAllowed[index]) {
						peer.ModSyncAcceptedModules[index] = false;
						peer.ModSyncDeclinedModules[index] = true;
						continue;
					}
				}
				++acceptedCount;
			}
			if (unresolvedConsent > 0) {
				return;
			}
			if (acceptedCount == 0) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::Declined, "no accepted modules remain after overwrite consent", nowUs);
				return;
			}
			if (peer.ModSyncLastFileListSentUs != 0 && nowUs >= peer.ModSyncLastFileListSentUs && nowUs - peer.ModSyncLastFileListSentUs < NetProtocol::c_ModSyncFileListIntervalMs * 1000ULL) {
				return; // Pace bounded file-list frames per peer (slow-client inbound queue safety).
			}
			for (size_t index = 0; index < moduleCount; ++index) {
				if (!peer.ModSyncAcceptedModules[index] || peer.ModSyncFilesSent[index]) {
					continue;
				}
				// One bounded file-list message per trigger/poll keeps the client inbound queue bounded.
				if (!HostSendNextModuleFileList(peer, index, nowUs)) {
					return;
				}
				break;
			}
			TouchHostPeerSync(peer, nowUs);
		}

		void HostHandleClientManifestResponse(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModManifestResponseMessage response;
			if (!NetProtocol::DecodeModManifestResponsePayload(AsBytes(payload), response)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "malformed ManifestResponse", nowUs);
				return;
			}
			if (!peer.ModSyncPending || peer.ModSyncOfferSent || peer.ModSyncClientManifestReceived) {
				return;
			}
			peer.ModSyncClientManifestReceived = true;
			TouchHostPeerSync(peer, nowUs);
			EnsureLocalManifest(false);
			if (!LocalManifestReady || LocalManifestFailed) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "host manifest unavailable: " + LocalManifestError, nowUs);
				return;
			}
			const ModManifest::Manifest clientView = MakeManifestView(response);
			const ModManifest::DiffSummary diff = ModManifest::Diff(clientView, LocalManifest);

			// N2: pre-reject differences that sync cannot repair (official module mismatches or extra
			// client-only user modules) before offering/installing anything.
			const bool clientSummaryTruncated = (response.Flags & 0x01U) != 0;
			bool hasUnsyncableDiff = false;
			for (const ModManifest::ModuleRecord& hostModule: LocalManifest.Modules) {
				const ModManifest::ModuleRecord* clientModule = ModManifest::FindModule(clientView, hostModule.Name, hostModule.Kind);
				if (hostModule.Kind == ModManifest::ModuleKind::Official) {
					if (clientModule == nullptr) {
						if (!clientSummaryTruncated) {
							hasUnsyncableDiff = true;
							break;
						}
					} else if (!Sha256::Equal(clientModule->Digest, hostModule.Digest)) {
						hasUnsyncableDiff = true;
						break;
					}
				}
			}
			if (!hasUnsyncableDiff) {
				for (const ModManifest::ModuleRecord& clientModule: clientView.Modules) {
					const ModManifest::ModuleRecord* hostModule = ModManifest::FindModule(LocalManifest, clientModule.Name, clientModule.Kind);
					if (clientModule.Kind == ModManifest::ModuleKind::Official && hostModule == nullptr) {
						hasUnsyncableDiff = true;
						break;
					}
					if (clientModule.Kind == ModManifest::ModuleKind::User && hostModule == nullptr) {
						hasUnsyncableDiff = true; // Client-only mod cannot be removed by host sync.
						break;
					}
				}
			}
			if (hasUnsyncableDiff) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::NoSyncableModules, "manifest differences include official data or client-only mods that cannot be synced", nowUs);
				return;
			}

			NetProtocol::ModSyncOfferMessage offer;
			offer.SessionId = peer.ModSyncSessionId;
			if (!RandomNonZeroU32(offer.OfferId)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "random source failed", nowUs);
				return;
			}
			offer.HostManifestDigest = LocalManifest.Digest;
			offer.ClientManifestDigest = response.OverallDigest;
			uint64_t totalBytes = 0;
			uint32_t totalFiles = 0;
			bool limitsExceeded = false;
			for (const ModManifest::ModuleRecord& module: LocalManifest.Modules) {
				if (module.Kind != ModManifest::ModuleKind::User) {
					continue;
				}
				const ModManifest::ModuleRecord* clientModule = ModManifest::FindModule(clientView, module.Name, ModManifest::ModuleKind::User);
				if (clientModule && Sha256::Equal(clientModule->Digest, module.Digest)) {
					continue;
				}
				if (module.Files.empty() || module.Files.size() > NetProtocol::c_MaxSyncFilesPerModule || module.TotalBytes > NetProtocol::c_MaxSyncTotalBytes) {
					limitsExceeded = true;
					break;
				}
				if (offer.Modules.size() >= NetProtocol::c_MaxSyncOfferModules) {
					limitsExceeded = true;
					break;
				}
				if (static_cast<uint64_t>(totalFiles) + module.Files.size() > NetProtocol::c_MaxSyncTotalFiles || totalBytes + module.TotalBytes > NetProtocol::c_MaxSyncTotalBytes) {
					limitsExceeded = true;
					break;
				}
				for (const ModManifest::FileRecord& file: module.Files) {
					ModSync::PathStatus pathStatus = ModSync::PathStatus::Ok;
					if (file.Size > NetProtocol::c_MaxSyncFileBytes || !ModSync::ValidateRelativePath(file.Path, pathStatus)) {
						limitsExceeded = true;
						break;
					}
				}
				if (limitsExceeded) {
					break;
				}
				NetProtocol::ModSyncOfferModule offerModule;
				offerModule.Kind = NetProtocol::c_ModSyncKindUser;
				offerModule.Name = module.Name;
				offerModule.Digest = module.Digest;
				offerModule.FileCount = static_cast<uint32_t>(module.Files.size());
				offerModule.TotalBytes = module.TotalBytes;
				offerModule.OverwriteNeeded = clientModule != nullptr && !Sha256::Equal(clientModule->Digest, module.Digest);
				totalFiles += offerModule.FileCount;
				totalBytes += offerModule.TotalBytes;
				offer.Modules.push_back(std::move(offerModule));
			}
			if (limitsExceeded) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::LimitsExceeded, "sync offer exceeds file/size/module limits", nowUs);
				return;
			}
			if (offer.Modules.empty()) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::NoSyncableModules, "no syncable non-official module differences (official data or extra mods mismatch)", nowUs);
				return;
			}
			offer.TotalFiles = totalFiles;
			offer.TotalBytes = totalBytes;
			for (const NetProtocol::ModSyncOfferModule& offerModule: offer.Modules) {
				const ModManifest::ModuleRecord* module = ModManifest::FindModule(LocalManifest, offerModule.Name, ModManifest::ModuleKind::User);
				std::vector<NetProtocol::ModSyncFileEntry> files;
				if (module) {
					files.reserve(module->Files.size());
					for (const ModManifest::FileRecord& file: module->Files) {
						NetProtocol::ModSyncFileEntry entry;
						entry.Path = file.Path;
						entry.Size = file.Size;
						entry.Hash = file.Hash;
						files.push_back(std::move(entry));
					}
				}
				peer.ModSyncOfferFiles[offerModule.Name] = std::move(files);
			}
			std::vector<uint8_t> offerPayload;
			if (!NetProtocol::EncodeModSyncOfferPayload(offer, offerPayload)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "failed to encode SyncOffer", nowUs);
				return;
			}
			if (!HostSendModManifestResponse(peer, 0)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "host failed to encode/send ManifestResponse", nowUs);
				return;
			}
			if (!peer.Conn || !peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModSyncOffer), offerPayload)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "failed to send SyncOffer", nowUs);
				return;
			}
			peer.ModSyncOfferModules = offer.Modules;
			peer.ModSyncOfferId = offer.OfferId;
			peer.ModSyncOfferSent = true;
			peer.ModSyncTotalFiles = totalFiles;
			peer.ModSyncTotalBytes = totalBytes;
			const size_t moduleCount = offer.Modules.size();
			peer.ModSyncAcceptedModules.assign(moduleCount, false);
			peer.ModSyncConsentNeeded.assign(moduleCount, false);
			peer.ModSyncConsentReceived.assign(moduleCount, false);
			peer.ModSyncConsentAllowed.assign(moduleCount, false);
			peer.ModSyncDeclinedModules.assign(moduleCount, false);
			peer.ModSyncFilesSent.assign(moduleCount, false);
			peer.ModSyncFilesNextIndex.assign(moduleCount, 0);
			peer.ModSyncPreviewNextModule = 0;
			TouchHostPeerSync(peer, nowUs);
			RecordModMismatchLine("slot " + FormatSlot(peer.Slot) + " manifest mismatch (" + diff.Format(0) + "); offered " + std::to_string(moduleCount) + " module(s), " + std::to_string(totalFiles) + " file(s)");
			RTE::NetLog::Instance().LogFields(0, "mod_sync_offer", {{"slot", std::to_string(peer.Slot)}, {"modules", std::to_string(moduleCount)}, {"files", std::to_string(totalFiles)}, {"bytes", std::to_string(totalBytes)}});
		}

		void HostHandleClientAccept(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncAcceptMessage accept;
			if (!NetProtocol::DecodeModSyncAcceptPayload(AsBytes(payload), accept)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "malformed SyncAccept", nowUs);
				return;
			}
			if (!peer.ModSyncPending || !peer.ModSyncOfferSent || peer.ModSyncAccepted || peer.ModSyncCompleteReceived) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "unexpected SyncAccept", nowUs);
				return;
			}
			if (accept.SessionId != peer.ModSyncSessionId) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::SessionMismatch, "SyncAccept session mismatch", nowUs);
				return;
			}
			if (peer.ModSyncOfferModules.empty() || (accept.AcceptedMask >> peer.ModSyncOfferModules.size()) != 0) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "SyncAccept mask out of range", nowUs);
				return;
			}
			peer.ModSyncAccepted = true;
			size_t acceptedCount = 0;
			for (size_t index = 0; index < peer.ModSyncOfferModules.size(); ++index) {
				const bool bit = (accept.AcceptedMask & (1U << index)) != 0;
				peer.ModSyncAcceptedModules[index] = bit;
				peer.ModSyncDeclinedModules[index] = !bit;
				if (bit) {
					++acceptedCount;
					if (peer.ModSyncOfferModules[index].OverwriteNeeded) {
						peer.ModSyncConsentNeeded[index] = true;
					}
				}
			}
			TouchHostPeerSync(peer, nowUs);
			RTE::NetLog::Instance().LogFields(0, "mod_sync_accept", {{"slot", std::to_string(peer.Slot)}, {"modules", std::to_string(acceptedCount)}});
			HostTryStartModuleFiles(peer, nowUs);
		}

		void HostHandleOverwriteConsent(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncOverwriteConsentMessage consent;
			if (!NetProtocol::DecodeModSyncOverwriteConsentPayload(AsBytes(payload), consent)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "malformed OverwriteConsent", nowUs);
				return;
			}
			if (!peer.ModSyncPending || !peer.ModSyncOfferSent || !peer.ModSyncAccepted || peer.ModSyncCompleteReceived) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "unexpected OverwriteConsent", nowUs);
				return;
			}
			if (consent.SessionId != peer.ModSyncSessionId) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::SessionMismatch, "OverwriteConsent session mismatch", nowUs);
				return;
			}
			size_t moduleIndex = peer.ModSyncOfferModules.size();
			for (size_t index = 0; index < peer.ModSyncOfferModules.size(); ++index) {
				if (peer.ModSyncOfferModules[index].Name == consent.ModuleName) {
					moduleIndex = index;
					break;
				}
			}
			if (moduleIndex >= peer.ModSyncOfferModules.size()) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::NotOffered, "OverwriteConsent for non-offered module", nowUs);
				return;
			}
			if (!peer.ModSyncAcceptedModules[moduleIndex]) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "unexpected OverwriteConsent module", nowUs);
				return;
			}
			if (peer.ModSyncConsentReceived[moduleIndex]) {
				return; // Idempotent duplicate consent frame.
			}
			// The client may know of an inactive/disabled on-disk target the host manifest did not see;
			// accept its explicit per-module decision for any accepted offered module.
			peer.ModSyncConsentNeeded[moduleIndex] = true;
			peer.ModSyncConsentReceived[moduleIndex] = true;
			peer.ModSyncConsentAllowed[moduleIndex] = consent.Allow != 0;
			if (consent.Allow == 0) {
				peer.ModSyncAcceptedModules[moduleIndex] = false;
				peer.ModSyncDeclinedModules[moduleIndex] = true;
			}
			TouchHostPeerSync(peer, nowUs);
			RTE::NetLog::Instance().LogFields(0, "mod_sync_consent", {{"slot", std::to_string(peer.Slot)}, {"module", consent.ModuleName}, {"allow", consent.Allow != 0 ? "1" : "0"}});
			HostTryStartModuleFiles(peer, nowUs);
		}

		void HostHandleDecline(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncDeclineMessage decline;
			if (!NetProtocol::DecodeModSyncDeclinePayload(AsBytes(payload), decline)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "malformed SyncDecline", nowUs);
				return;
			}
			if (decline.SessionId != peer.ModSyncSessionId) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::SessionMismatch, "SyncDecline session mismatch", nowUs);
				return;
			}
			RecordModMismatchLine("slot " + FormatSlot(peer.Slot) + " declined mod sync" + (decline.Reason.empty() ? std::string() : (": " + decline.Reason)));
			RTE::NetLog::Instance().LogFields(0, "mod_sync_declined", {{"slot", std::to_string(peer.Slot)}, {"reason", decline.Reason}});
			peer.ModSyncLastActivityUs = nowUs;
			if (peer.Conn) {
				peer.Conn->RequestDisconnect(0, "mod sync declined");
			}
			peer.RemoveRequested = true;
		}

		void HostHandleChunkRequest(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncChunkRequestMessage request;
			if (!NetProtocol::DecodeModSyncChunkRequestPayload(AsBytes(payload), request)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "malformed ChunkRequest", nowUs);
				return;
			}
			if (!peer.ModSyncPending || !peer.ModSyncOfferSent || !peer.ModSyncAccepted || peer.ModSyncCompleteReceived) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "unexpected ChunkRequest", nowUs);
				return;
			}
			if (request.SessionId != peer.ModSyncSessionId) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::SessionMismatch, "ChunkRequest session mismatch", nowUs);
				return;
			}
			size_t moduleIndex = peer.ModSyncOfferModules.size();
			for (size_t index = 0; index < peer.ModSyncOfferModules.size(); ++index) {
				if (peer.ModSyncOfferModules[index].Name == request.ModuleName) {
					moduleIndex = index;
					break;
				}
			}
			if (moduleIndex >= peer.ModSyncOfferModules.size() || !peer.ModSyncAcceptedModules[moduleIndex] || !peer.ModSyncFilesSent[moduleIndex]) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::NotOffered, "ChunkRequest for non-accepted module", nowUs);
				return;
			}
			if (peer.ModSyncConsentNeeded[moduleIndex] && (!peer.ModSyncConsentReceived[moduleIndex] || !peer.ModSyncConsentAllowed[moduleIndex])) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::ConsentRequired, "overwrite consent missing", nowUs);
				return;
			}
			const auto filesIt = peer.ModSyncOfferFiles.find(request.ModuleName);
			if (filesIt == peer.ModSyncOfferFiles.end()) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::NotOffered, "module file list missing", nowUs);
				return;
			}
			const NetProtocol::ModSyncFileEntry* fileEntry = nullptr;
			for (const NetProtocol::ModSyncFileEntry& entry: filesIt->second) {
				if (entry.Path == request.Path) {
					fileEntry = &entry;
					break;
				}
			}
			if (fileEntry == nullptr) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadPath, "ChunkRequest for non-offered path", nowUs);
				return;
			}
			if (!ModSync::ValidateChunkRange(fileEntry->Size, request.Offset, request.Length)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "ChunkRequest out of range", nowUs);
				return;
			}
			if (!peer.ModSyncChunkLimiter.Consume(nowUs, 1)) {
				++RateLimitedMessages;
				RTE::NetLog::Instance().LogFields(0, "rate_limit", {{"slot", std::to_string(peer.Slot)}, {"kind", "mod_sync_chunk"}});
				return;
			}
			std::vector<uint8_t> bytes;
			Sha256::Digest chunkHash{};
			const bool cachedMatch = peer.ModSyncLastChunkValid && peer.ModSyncLastChunkSession == peer.ModSyncSessionId && peer.ModSyncLastChunkModule == request.ModuleName && peer.ModSyncLastChunkPath == request.Path && peer.ModSyncLastChunkOffset == request.Offset && peer.ModSyncLastChunkLength == request.Length;
			if (cachedMatch) {
				// Retried identical request (client resend loop): return the identical chunk bytes/hash.
				bytes = peer.ModSyncLastChunkBytes;
				chunkHash = peer.ModSyncLastChunkHash;
			} else {
				std::string readError;
				if (!ModSync::ReadChunkFromModule(SyncModsRoot, request.ModuleName, request.Path, request.Offset, request.Length, bytes, chunkHash, readError)) {
					AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadPath, readError, nowUs);
					return;
				}
				peer.ModSyncLastChunkValid = true;
				peer.ModSyncLastChunkSession = peer.ModSyncSessionId;
				peer.ModSyncLastChunkModule = request.ModuleName;
				peer.ModSyncLastChunkPath = request.Path;
				peer.ModSyncLastChunkOffset = request.Offset;
				peer.ModSyncLastChunkLength = request.Length;
				peer.ModSyncLastChunkBytes = bytes;
				peer.ModSyncLastChunkHash = chunkHash;
			}
			NetProtocol::ModSyncChunkMessage chunk;
			chunk.SessionId = peer.ModSyncSessionId;
			chunk.ModuleName = request.ModuleName;
			chunk.Path = request.Path;
			chunk.Offset = request.Offset;
			chunk.Bytes = std::move(bytes);
			chunk.ChunkHash = chunkHash;
			std::vector<uint8_t> chunkPayload;
			if (!NetProtocol::EncodeModSyncChunkPayload(chunk, chunkPayload) || !peer.Conn || !peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModSyncChunk), chunkPayload)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "failed to send Chunk", nowUs);
				return;
			}
			TouchHostPeerSync(peer, nowUs);
		}

		void HostHandleFileComplete(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncFileCompleteMessage complete;
			if (!NetProtocol::DecodeModSyncFileCompletePayload(AsBytes(payload), complete)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "malformed SyncFileComplete", nowUs);
				return;
			}
			if (!peer.ModSyncPending || !peer.ModSyncOfferSent || !peer.ModSyncAccepted || peer.ModSyncCompleteReceived) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "unexpected SyncFileComplete", nowUs);
				return;
			}
			if (complete.SessionId != peer.ModSyncSessionId) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::SessionMismatch, "SyncFileComplete session mismatch", nowUs);
				return;
			}
			const auto filesIt = peer.ModSyncOfferFiles.find(complete.ModuleName);
			if (filesIt == peer.ModSyncOfferFiles.end()) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::NotOffered, "SyncFileComplete for non-offered module", nowUs);
				return;
			}
			const NetProtocol::ModSyncFileEntry* fileEntry = nullptr;
			for (const NetProtocol::ModSyncFileEntry& entry: filesIt->second) {
				if (entry.Path == complete.Path) {
					fileEntry = &entry;
					break;
				}
			}
			if (fileEntry == nullptr) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::NotOffered, "SyncFileComplete for non-offered path", nowUs);
				return;
			}
			if (!Sha256::Equal(fileEntry->Hash, complete.FileHash)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::FileHashMismatch, "SyncFileComplete hash mismatch", nowUs);
				return;
			}
			const std::string key = complete.ModuleName + "/" + complete.Path;
			if (peer.ModSyncVerifiedPaths.insert(key).second) {
				++peer.ModSyncFilesVerified;
				peer.ModSyncBytesVerified += fileEntry->Size;
				NetProtocol::ModSyncProgressMessage progress;
				progress.SessionId = peer.ModSyncSessionId;
				progress.FilesVerified = peer.ModSyncFilesVerified;
				progress.FilesTotal = peer.ModSyncTotalFiles;
				progress.BytesVerified = peer.ModSyncBytesVerified;
				progress.BytesTotal = peer.ModSyncTotalBytes;
				std::vector<uint8_t> progressPayload;
				if (peer.Conn && NetProtocol::EncodeModSyncProgressPayload(progress, progressPayload)) {
					peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModSyncProgress), progressPayload);
				}
				if (peer.ModSyncFilesVerified <= 4 || peer.ModSyncFilesVerified % 32 == 0 || peer.ModSyncFilesVerified >= progress.FilesTotal) {
					RTE::NetLog::Instance().LogFields(0, "mod_sync_progress", {{"slot", std::to_string(peer.Slot)}, {"files", std::to_string(peer.ModSyncFilesVerified) + "/" + std::to_string(progress.FilesTotal)}, {"bytes", std::to_string(peer.ModSyncBytesVerified) + "/" + std::to_string(progress.BytesTotal)}});
				}
			}
			TouchHostPeerSync(peer, nowUs);
		}

		void HostHandleSyncComplete(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncCompleteMessage complete;
			if (!NetProtocol::DecodeModSyncCompletePayload(AsBytes(payload), complete)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "malformed SyncComplete", nowUs);
				return;
			}
			if (!peer.ModSyncPending || !peer.ModSyncOfferSent || !peer.ModSyncAccepted || peer.ModSyncCompleteReceived) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "unexpected SyncComplete", nowUs);
				return;
			}
			if (complete.SessionId != peer.ModSyncSessionId) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::SessionMismatch, "SyncComplete session mismatch", nowUs);
				return;
			}
			peer.ModSyncCompleteReceived = true;
			TouchHostPeerSync(peer, nowUs);
			EnsureLocalManifest(false);
			if (!LocalManifestReady || LocalManifestFailed) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "host manifest unavailable: " + (LocalManifestError.empty() ? std::string("manifest computation failed") : LocalManifestError), nowUs);
				return;
			}
			if (complete.Result != 0) {
				NetProtocol::ModSyncResultMessage result;
				result.SessionId = peer.ModSyncSessionId;
				result.Result = static_cast<uint8_t>(NetProtocol::ModSyncResultCode::Failed);
				result.HostManifestDigest = LocalManifest.Digest;
				result.Detail = complete.Detail.empty() ? "client reported sync failure" : complete.Detail;
				std::vector<uint8_t> resultPayload;
				if (peer.Conn && NetProtocol::EncodeModSyncResultPayload(result, resultPayload)) {
					peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModSyncResult), resultPayload);
				}
				RecordModMismatchLine("slot " + FormatSlot(peer.Slot) + " mod sync failed on client: " + result.Detail);
				RTE::NetLog::Instance().LogFields(0, "mod_sync_failed", {{"slot", std::to_string(peer.Slot)}, {"detail", result.Detail}});
				if (peer.Conn) {
					peer.Conn->RequestDisconnect(0, "mod sync failed");
				}
				peer.RemoveRequested = true;
				return;
			}
			EnsureLocalManifest(false);
			if (!Sha256::Equal(complete.NewManifestDigest, LocalManifest.Digest)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::DigestMismatch, "installed manifest still differs from host", nowUs);
				return;
			}
			// Phase 8 documented reload fallback: in-process PresetMan reload in the lobby is not attempted;
			// the host confirms the verified install, keeps its slot policy and asks the client to restart/rejoin.
			NetProtocol::ModSyncResultMessage result;
			result.SessionId = peer.ModSyncSessionId;
			result.Result = static_cast<uint8_t>(NetProtocol::ModSyncResultCode::RestartRequired);
			result.HostManifestDigest = LocalManifest.Digest;
			result.Detail = "mods installed; restart and rejoin";
			std::vector<uint8_t> resultPayload;
			if (peer.Conn && NetProtocol::EncodeModSyncResultPayload(result, resultPayload)) {
				peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ModSyncResult), resultPayload);
			}
			RecordModMismatchLine("slot " + FormatSlot(peer.Slot) + " mods synced and verified; restart and rejoin");
			RTE::NetLog::Instance().LogFields(0, "mod_sync_complete", {{"slot", std::to_string(peer.Slot)}, {"digest", ShortHexText(LocalManifestHex, 16)}});
			if (peer.Conn) {
				peer.Conn->RequestDisconnect(0, "mods installed; restart and rejoin");
			}
			peer.RemoveRequested = true;
		}

		void HostHandleSyncError(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncErrorMessage error;
			if (!NetProtocol::DecodeModSyncErrorPayload(AsBytes(payload), error)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "malformed ModSyncError", nowUs);
				return;
			}
			if (peer.ModSyncSessionId != 0 && error.SessionId != peer.ModSyncSessionId) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::SessionMismatch, "ModSyncError session mismatch", nowUs);
				return;
			}
			RecordModMismatchLine("slot " + FormatSlot(peer.Slot) + " mod sync error: " + NetProtocol::ModSyncErrorCodeName(error.Code) + (error.Detail.empty() ? std::string() : (" " + error.Detail)));
			RTE::NetLog::Instance().LogFields(0, "mod_sync_error", {{"slot", std::to_string(peer.Slot)}, {"code", NetProtocol::ModSyncErrorCodeName(error.Code)}, {"detail", error.Detail}});
			peer.ModSyncLastActivityUs = nowUs;
			if (peer.Conn) {
				peer.Conn->RequestDisconnect(0, "mod sync error");
			}
			peer.RemoveRequested = true;
		}

		void HostHandleManifestRequest(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModManifestRequestMessage request;
			if (!NetProtocol::DecodeModManifestRequestPayload(AsBytes(payload), request)) {
				AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::BadRequest, "malformed ManifestRequest", nowUs);
				return;
			}
			if (!HostSendModManifestResponse(peer, request.RequestId)) {
				if (peer.ModSyncPending) {
					AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::InternalError, "host failed to encode/send ManifestResponse", nowUs);
				}
				return;
			}
			if (peer.ModSyncPending) {
				TouchHostPeerSync(peer, nowUs);
			}
		}

		bool SendClientControlMessage(NetProtocol::MessageType type, const std::vector<uint8_t>& payload) {
			if (!ClientConnection) {
				return false;
			}
			return ClientConnection->SendControlMessage(static_cast<uint16_t>(type), payload);
		}

		bool SendClientManifestResponse(uint32_t requestId, uint64_t nowUs, std::string& outError) {
			outError.clear();
			EnsureLocalManifest(false);
			if (!LocalManifestReady || LocalManifestFailed) {
				outError = "local manifest unavailable: " + (LocalManifestError.empty() ? std::string("manifest computation failed") : LocalManifestError);
				return false;
			}
			const NetProtocol::ModManifestResponseMessage response = BuildLocalManifestResponse(requestId);
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeModManifestResponsePayload(response, payload)) {
				outError = "failed to encode ManifestResponse";
				return false;
			}
			if (!SendClientControlMessage(NetProtocol::MessageType::ModManifestResponse, payload)) {
				outError = "failed to send ManifestResponse";
				return false;
			}
			TouchClientSync(nowUs);
			return true;
		}

		void FailClientModSync(NetProtocol::ModSyncErrorCode code, const std::string& detail, uint64_t nowUs, bool sendError = true) {
			RTE::NetLog::Instance().LogFields(0, "mod_sync_failed", {{"code", NetProtocol::ModSyncErrorCodeName(code)}, {"detail", detail}});
			if (sendError && SyncSessionId != 0) {
				NetProtocol::ModSyncErrorMessage error;
				error.SessionId = SyncSessionId;
				error.Code = code;
				error.Detail = detail;
				std::vector<uint8_t> payload;
				if (NetProtocol::EncodeModSyncErrorPayload(error, payload)) {
					SendClientControlMessage(NetProtocol::MessageType::ModSyncError, payload);
				}
			}
			if (SyncStagingBegun) {
				SyncStaging.Cleanup();
				SyncStagingBegun = false;
			}
			SyncState = ModSyncState::Failed;
			SyncErrorDetail = detail.empty() ? std::string(NetProtocol::ModSyncErrorCodeName(code)) : detail;
			SyncStatusText = "Mod sync failed: " + SyncErrorDetail;
			SyncRestartRequired = false;
			SyncWaitingForResult = false;
			SyncAwaitingChunk = false;
			SyncLastActivityUs = nowUs;
			if (ClientConnection) {
				ClientConnection->RequestDisconnect(0, "mod sync failed");
			}
		}

		bool ClientDeclineInternal(const std::string& reason, uint64_t nowUs) {
			NetProtocol::ModSyncDeclineMessage decline;
			decline.SessionId = SyncSessionId;
			decline.Reason = reason;
			std::vector<uint8_t> payload;
			if (SyncSessionId != 0 && NetProtocol::EncodeModSyncDeclinePayload(decline, payload)) {
				SendClientControlMessage(NetProtocol::MessageType::ModSyncDecline, payload);
			}
			if (SyncStagingBegun) {
				SyncStaging.Cleanup();
				SyncStagingBegun = false;
			}
			SyncState = ModSyncState::Declined;
			SyncStatusText = "Mod sync declined";
			SyncRestartRequired = false;
			SyncWaitingForResult = false;
			SyncAwaitingChunk = false;
			SyncLastActivityUs = nowUs;
			RTE::NetLog::Instance().LogFields(0, "mod_sync_declined_sent", {{"reason", reason}});
			if (ClientConnection) {
				ClientConnection->RequestDisconnect(0, "mod sync declined");
			}
			return true;
		}

		bool ClientSendAcceptDecisions(uint64_t nowUs) {
			if (SyncState != ModSyncState::OfferPending || !ClientConnection || SyncSessionId == 0 || !AllClientPreviewsComplete()) {
				return false;
			}
			uint32_t acceptedMask = 0;
			size_t acceptedCount = 0;
			for (size_t index = 0; index < SyncModules.size(); ++index) {
				ClientSyncModule& module = SyncModules[index];
				const bool accept = module.Accepted && (!module.OverwriteNeeded || module.OverwriteConsent);
				module.Decided = true;
				if (accept) {
					module.Accepted = true;
					module.Declined = false;
					acceptedMask |= (1U << index);
					++acceptedCount;
				} else {
					module.Accepted = false;
					module.Declined = true;
				}
			}
			if (acceptedCount == 0) {
				return ClientDeclineInternal("declined by user", nowUs);
			}
			NetProtocol::ModSyncAcceptMessage accept;
			accept.SessionId = SyncSessionId;
			accept.AcceptedMask = acceptedMask;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeModSyncAcceptPayload(accept, payload) || !SendClientControlMessage(NetProtocol::MessageType::ModSyncAccept, payload)) {
				return false;
			}
			for (const ClientSyncModule& module: SyncModules) {
				if (!module.Accepted) {
					continue;
				}
				// N1: acknowledge host-flagged overwrite-needed modules explicitly even when the local
				// target resolved identical (no actual overwrite needed), so the host is never left
				// waiting for a consent frame that the client would otherwise not send.
				const bool consentResolved = module.OverwriteNeeded && module.OverwriteConsent;
				const bool ackHostFlag = module.Offer.OverwriteNeeded && !module.OverwriteNeeded;
				if (!consentResolved && !ackHostFlag) {
					continue;
				}
				NetProtocol::ModSyncOverwriteConsentMessage consent;
				consent.SessionId = SyncSessionId;
				consent.ModuleName = module.Offer.Name;
				consent.Allow = 1;
				std::vector<uint8_t> consentPayload;
				if (!NetProtocol::EncodeModSyncOverwriteConsentPayload(consent, consentPayload) || !SendClientControlMessage(NetProtocol::MessageType::ModSyncOverwriteConsent, consentPayload)) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::InternalError, "failed to send OverwriteConsent", nowUs);
					return false;
				}
			}
			SyncState = ModSyncState::Transferring;
			SyncStatusText = "Receiving mods...";
			SyncLastActivityUs = nowUs;
			RTE::NetLog::Instance().LogFields(0, "mod_sync_accept_sent", {{"modules", std::to_string(acceptedCount)}, {"files", std::to_string(SyncFilesTotal)}, {"bytes", std::to_string(SyncBytesTotal)}});
			TouchClientSync(nowUs);
			return true;
		}

		void HandleClientManifestRequest(const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModManifestRequestMessage request;
			if (!NetProtocol::DecodeModManifestRequestPayload(AsBytes(payload), request)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "malformed ManifestRequest", nowUs);
				return;
			}
			const bool pendingHandshake = ClientConnection && !ClientConnection->IsEstablished();
			if (!pendingHandshake && SyncState == ModSyncState::Idle) {
				RTE::NetLog::Instance().LogFields(0, "mod_sync_stray", {{"type", "ManifestRequest"}});
				return; // Stray post-handshake frame from an established host: ignore safely.
			}
			if (pendingHandshake && SyncState == ModSyncState::Idle) {
				SyncState = ModSyncState::WaitingForOffer;
				SyncIsHost = false;
				SyncLastActivityUs = nowUs;
			}
			std::string sendError;
			if (!SendClientManifestResponse(request.RequestId, nowUs, sendError)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::InternalError, sendError, nowUs);
			}
		}

		void HandleClientManifestResponse(const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModManifestResponseMessage response;
			if (!NetProtocol::DecodeModManifestResponsePayload(AsBytes(payload), response)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "malformed ManifestResponse", nowUs);
				return;
			}
			const bool pendingHandshake = ClientConnection && !ClientConnection->IsEstablished();
			if (pendingHandshake && SyncState == ModSyncState::Idle) {
				SyncState = ModSyncState::WaitingForOffer;
				SyncIsHost = false;
			}
			if (SyncState == ModSyncState::WaitingForOffer || SyncState == ModSyncState::OfferPending) {
				SyncHostManifestDigest = response.OverallDigest;
				EnsureLocalManifest(false);
				if (!LocalManifestReady || LocalManifestFailed) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::InternalError, "local manifest unavailable: " + LocalManifestError, nowUs);
					return;
				}
				const ModManifest::DiffSummary diff = ModManifest::Diff(LocalManifest, MakeManifestView(response));
				SyncStatusText = "Manifest mismatch: " + diff.Format(0);
				TouchClientSync(nowUs);
			}
		}

		void HandleClientSyncOffer(const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncOfferMessage offer;
			if (!NetProtocol::DecodeModSyncOfferPayload(AsBytes(payload), offer)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "malformed SyncOffer", nowUs);
				return;
			}
			if (ClientConnection && ClientConnection->IsEstablished()) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "unexpected SyncOffer after handshake", nowUs);
				return;
			}
			if (SyncState != ModSyncState::Idle && SyncState != ModSyncState::WaitingForOffer) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "unexpected SyncOffer state", nowUs);
				return;
			}
			EnsureLocalManifest(false);
			if (!LocalManifestReady || LocalManifestFailed) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::InternalError, "local manifest unavailable (offer blocked): " + (LocalManifestError.empty() ? std::string("manifest computation failed") : LocalManifestError), nowUs);
				return;
			}
			if (!Sha256::Equal(offer.ClientManifestDigest, LocalManifest.Digest)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "host offer references a different local manifest; retry", nowUs);
				return;
			}
			UpdateSyncModsRoot();
			SyncIsHost = false;
			SyncSessionId = offer.SessionId;
			SyncOfferId = offer.OfferId;
			SyncHostManifestDigest = offer.HostManifestDigest;
			SyncClientManifestDigest = offer.ClientManifestDigest;
			SyncFilesTotal = offer.TotalFiles;
			SyncBytesTotal = offer.TotalBytes;
			SyncFilesCompleted = 0;
			SyncFilesVerified = 0;
			SyncBytesCompleted = 0;
			SyncBytesVerified = 0;
			SyncInstalledModules.clear();
			SyncLastChunkValid = false;
			SyncLastChunkSession = 0;
			SyncModules.clear();
			SyncModules.reserve(offer.Modules.size());
			std::set<std::string> seenOfferNamesLower;
			for (const NetProtocol::ModSyncOfferModule& offerModule: offer.Modules) {
				std::string loweredName = offerModule.Name;
				std::transform(loweredName.begin(), loweredName.end(), loweredName.begin(), [](unsigned char character) { return static_cast<char>(character >= 'A' && character <= 'Z' ? character - 'A' + 'a' : character); });
				if (!seenOfferNamesLower.insert(loweredName).second) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "offer contains case-insensitive duplicate module names", nowUs);
					return;
				}
				if (ModSync::HasCaseInsensitiveEntry(SyncModsRoot, offerModule.Name)) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::BadPath, "install target collides case-insensitively with existing module", nowUs);
					return;
				}
				ClientSyncModule module;
				module.Offer = offerModule;
				bool overwriteNeeded = offerModule.OverwriteNeeded;
				const std::string targetPath = SyncModsRoot + offerModule.Name;
				bool targetExists = false;
				if (ModSync::IsSymlinkOrReparse(targetPath, targetExists)) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::BadPath, "install target is a symlink/reparse point", nowUs);
					return;
				}
				if (targetExists) {
					ModManifest::ModuleRecord existingRecord;
					std::string scanError;
					const bool sameContent = ModManifest::ScanModuleDirectory(targetPath, offerModule.Name, ModManifest::ModuleKind::User, "Mods/" + offerModule.Name, existingRecord, scanError) && Sha256::Equal(existingRecord.Digest, offerModule.Digest);
					if (!sameContent) {
						overwriteNeeded = true;
					} else {
						overwriteNeeded = false; // Identical existing target needs no overwrite consent.
					}
				}
				module.OverwriteNeeded = overwriteNeeded;
				module.PreviewComplete = offerModule.FileCount == 0;
				SyncModules.push_back(std::move(module));
			}
			ModManifest::Manifest hostView;
			hostView.Digest = offer.HostManifestDigest;
			for (const ClientSyncModule& module: SyncModules) {
				ModManifest::ModuleRecord record;
				record.Name = module.Offer.Name;
				record.Kind = ModManifest::ModuleKind::User;
				record.Digest = module.Offer.Digest;
				record.TotalBytes = module.Offer.TotalBytes;
				hostView.Modules.push_back(std::move(record));
			}
			const ModManifest::DiffSummary diff = ModManifest::Diff(LocalManifest, hostView);
			SyncState = ModSyncState::OfferPending;
			SyncRestartRequired = false;
			SyncWaitingForResult = false;
			SyncAwaitingChunk = false;
			SyncResultDeadlineUs = 0;
			SyncLastChunkValid = false;
			SyncStatusText = "Mods differ: host offers " + std::to_string(SyncModules.size()) + " module(s), " + std::to_string(SyncFilesTotal) + " file(s), " + std::to_string(SyncBytesTotal) + " bytes";
			RecordModMismatchLine("host " + ShortHexText(DigestHex(offer.HostManifestDigest), 12) + " diff: " + diff.Format(0));
			TouchClientSync(nowUs);
			RTE::NetLog::Instance().LogFields(0, "mod_sync_offer_received", {{"session", std::to_string(SyncSessionId)}, {"modules", std::to_string(SyncModules.size())}, {"files", std::to_string(SyncFilesTotal)}, {"bytes", std::to_string(SyncBytesTotal)}});
		}

		void HandleClientSyncModuleFiles(const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncModuleFilesMessage list;
			if (!NetProtocol::DecodeModSyncModuleFilesPayload(AsBytes(payload), list)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "malformed SyncModuleFiles", nowUs);
				return;
			}
			if (list.SessionId != SyncSessionId) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::SessionMismatch, "SyncModuleFiles session mismatch", nowUs);
				return;
			}
			const bool isPreview = (list.Flags & 0x01U) != 0;
			if (isPreview && SyncState != ModSyncState::OfferPending) {
				if (SyncState == ModSyncState::Transferring || SyncState == ModSyncState::Installing || SyncState == ModSyncState::CompletedRestartRequired) {
					TouchClientSync(nowUs);
				} else if (SyncState != ModSyncState::Declined && SyncState != ModSyncState::Failed) {
					RTE::NetLog::Instance().LogFields(0, "mod_sync_stray", {{"type", "Preview"}});
				}
				return; // Late/stray pre-consent preview: ignore safely (never fails an active/installed sync).
			}
			if (SyncState != ModSyncState::Transferring && SyncState != ModSyncState::OfferPending) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "unexpected SyncModuleFiles", nowUs);
				return;
			}
			ClientSyncModule* module = nullptr;
			for (ClientSyncModule& candidate: SyncModules) {
				if (candidate.Offer.Name == list.ModuleName) {
					module = &candidate;
					break;
				}
			}
			if (module == nullptr) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::NotOffered, "SyncModuleFiles for non-offered module", nowUs);
				return;
			}
			if (SyncState == ModSyncState::OfferPending) {
				// Bounded pre-consent file-list preview (consent UI shows paths/sizes before Accept).
				if (!isPreview || list.StartIndex != 0 || list.TotalCount != module->Offer.FileCount || list.Files.size() > NetProtocol::c_MaxSyncModulePreviewEntries || list.Files.size() > list.TotalCount) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "invalid preview file list", nowUs);
					return;
				}
				if (!module->PreviewReceived || list.Files.size() > module->PreviewFiles.size()) {
					module->PreviewFiles = list.Files;
					module->PreviewReceived = true;
				}
				module->PreviewComplete = true;
				TouchClientSync(nowUs);
				return;
			}
			if (!module->Accepted || (module->OverwriteNeeded && !module->OverwriteConsent)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::NotOffered, "SyncModuleFiles for non-accepted module", nowUs);
				return;
			}
			if (list.TotalCount != module->Offer.FileCount || list.StartIndex != module->Files.size() || module->FilesReceived) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "SyncModuleFiles out of order or size mismatch", nowUs);
				return;
			}
			size_t totalFiles = 0;
			uint64_t totalBytes = 0;
			for (const ClientSyncModule& candidate: SyncModules) {
				totalFiles += candidate.Files.size();
				totalBytes += candidate.Offer.TotalBytes;
			}
			(void)totalBytes;
			if (static_cast<uint64_t>(totalFiles) + list.Files.size() > NetProtocol::c_MaxSyncTotalFiles) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::LimitsExceeded, "sync file count exceeds limit", nowUs);
				return;
			}
			for (const NetProtocol::ModSyncFileEntry& entry: list.Files) {
				std::string loweredNew = entry.Path;
				std::transform(loweredNew.begin(), loweredNew.end(), loweredNew.begin(), [](unsigned char character) { return static_cast<char>(character >= 'A' && character <= 'Z' ? character - 'A' + 'a' : character); });
				for (const NetProtocol::ModSyncFileEntry& existing: module->Files) {
					std::string loweredExisting = existing.Path;
					std::transform(loweredExisting.begin(), loweredExisting.end(), loweredExisting.begin(), [](unsigned char character) { return static_cast<char>(character >= 'A' && character <= 'Z' ? character - 'A' + 'a' : character); });
					if (loweredExisting == loweredNew) {
						FailClientModSync(NetProtocol::ModSyncErrorCode::BadPath, "duplicate file path (case-insensitive)", nowUs);
						return;
					}
					if (loweredNew.size() > loweredExisting.size() && loweredNew.compare(0, loweredExisting.size(), loweredExisting) == 0 && loweredNew[loweredExisting.size()] == '/') {
						FailClientModSync(NetProtocol::ModSyncErrorCode::BadPath, "file/directory path conflict", nowUs);
						return;
					}
					if (loweredExisting.size() > loweredNew.size() && loweredExisting.compare(0, loweredNew.size(), loweredNew) == 0 && loweredExisting[loweredNew.size()] == '/') {
						FailClientModSync(NetProtocol::ModSyncErrorCode::BadPath, "directory/file path conflict", nowUs);
						return;
					}
				}
				module->Files.push_back(entry);
			}
			if (module->Files.size() == list.TotalCount) {
				module->FilesReceived = true;
				RTE::NetLog::Instance().LogFields(0, "mod_sync_files_received", {{"module", module->Offer.Name}, {"files", std::to_string(module->Files.size())}});
			}
			TouchClientSync(nowUs);
		}

		bool SendClientChunkRequest(const ClientSyncModule& module, const NetProtocol::ModSyncFileEntry& file, uint64_t offset, uint32_t length) {
			NetProtocol::ModSyncChunkRequestMessage request;
			request.SessionId = SyncSessionId;
			request.ModuleName = module.Offer.Name;
			request.Path = file.Path;
			request.Offset = offset;
			request.Length = length;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeModSyncChunkRequestPayload(request, payload)) {
				return false;
			}
			return SendClientControlMessage(NetProtocol::MessageType::ModSyncChunkRequest, payload);
		}

		bool SendClientFileComplete(const ClientSyncModule& module, const NetProtocol::ModSyncFileEntry& file) {
			NetProtocol::ModSyncFileCompleteMessage complete;
			complete.SessionId = SyncSessionId;
			complete.ModuleName = module.Offer.Name;
			complete.Path = file.Path;
			complete.FileHash = file.Hash;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeModSyncFileCompletePayload(complete, payload)) {
				return false;
			}
			return SendClientControlMessage(NetProtocol::MessageType::ModSyncFileComplete, payload);
		}

		void HandleClientSyncChunk(const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncChunkMessage chunk;
			if (!NetProtocol::DecodeModSyncChunkPayload(AsBytes(payload), chunk)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "malformed Chunk", nowUs);
				return;
			}
			// Duplicate retry tolerance (checked before the Transferring state gate): an identical already-applied
			// chunk (same session/module/path/offset/length/hash) is ignored in Transferring, Installing, and
			// CompletedRestartRequired (a retried final-chunk duplicate can arrive after CompleteClientSync), but
			// a tampered/mismatched duplicate hash/offset still fails closed.
			if (SyncLastChunkValid) {
				const ModSync::ChunkIdentity lastChunk{SyncLastChunkSession, SyncLastChunkModule, SyncLastChunkPath, SyncLastChunkOffset, SyncLastChunkLength, SyncLastChunkHash};
				const ModSync::ChunkIdentity incomingChunk{chunk.SessionId, chunk.ModuleName, chunk.Path, chunk.Offset, static_cast<uint32_t>(chunk.Bytes.size()), chunk.ChunkHash};
				if (ModSync::MatchesChunkIdentity(lastChunk, incomingChunk)) {
					if (!ModSync::VerifyChunkHash(std::span<const uint8_t>(chunk.Bytes.data(), chunk.Bytes.size()), chunk.ChunkHash)) {
						FailClientModSync(NetProtocol::ModSyncErrorCode::ChunkHashMismatch, "duplicate chunk hash mismatch", nowUs);
						return;
					}
					if (SyncState == ModSyncState::Transferring || SyncState == ModSyncState::Installing || SyncState == ModSyncState::CompletedRestartRequired) {
						TouchClientSync(nowUs);
						return;
					}
				}
			}
			if (SyncState != ModSyncState::Transferring || chunk.SessionId != SyncSessionId) {
				FailClientModSync(SyncState == ModSyncState::Transferring ? NetProtocol::ModSyncErrorCode::SessionMismatch : NetProtocol::ModSyncErrorCode::BadRequest, "unexpected Chunk", nowUs);
				return;
			}
			if (!SyncAwaitingChunk || SyncCurrentModuleIndex >= SyncModules.size()) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "unsolicited Chunk", nowUs);
				return;
			}
			ClientSyncModule& module = SyncModules[SyncCurrentModuleIndex];
			if (SyncCurrentFileIndex >= module.Files.size()) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "Chunk without pending file", nowUs);
				return;
			}
			const NetProtocol::ModSyncFileEntry& file = module.Files[SyncCurrentFileIndex];
			if (chunk.ModuleName != module.Offer.Name || chunk.Path != file.Path || chunk.Offset != SyncAwaitingChunkOffset || chunk.Bytes.size() != SyncAwaitingChunkLength) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::SizeMismatch, "Chunk does not match pending request", nowUs);
				return;
			}
			std::string applyError;
			if (!SyncStaging.ApplyChunk(module.Offer.Name, file.Path, chunk.Offset, chunk.Bytes.data(), chunk.Bytes.size(), chunk.ChunkHash, applyError)) {
				const NetProtocol::ModSyncErrorCode code = applyError.find("hash") != std::string::npos ? NetProtocol::ModSyncErrorCode::ChunkHashMismatch : NetProtocol::ModSyncErrorCode::SizeMismatch;
				FailClientModSync(code, applyError, nowUs);
				return;
			}
			SyncLastChunkValid = true;
			SyncLastChunkSession = SyncSessionId;
			SyncLastChunkModule = chunk.ModuleName;
			SyncLastChunkPath = chunk.Path;
			SyncLastChunkOffset = chunk.Offset;
			SyncLastChunkLength = static_cast<uint32_t>(chunk.Bytes.size());
			SyncLastChunkHash = chunk.ChunkHash;
			SyncAwaitingChunk = false;
			SyncAwaitingChunkOffset = 0;
			SyncAwaitingChunkLength = 0;
			SyncCurrentFileOffset += static_cast<uint64_t>(chunk.Bytes.size());
			SyncBytesCompleted += static_cast<uint64_t>(chunk.Bytes.size());
			SyncBytesVerified = SyncBytesCompleted;
			TouchClientSync(nowUs);
			if (SyncCurrentFileOffset >= file.Size) {
				std::string finishError;
				if (!SyncStaging.FinishFile(module.Offer.Name, file.Path, finishError)) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::FileHashMismatch, finishError, nowUs);
					return;
				}
				SendClientFileComplete(module, file);
				++SyncFilesCompleted;
				SyncFilesVerified = SyncFilesCompleted;
				++SyncCurrentFileIndex;
				SyncCurrentFileOffset = 0;
			}
		}

		void HandleClientSyncError(const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncErrorMessage error;
			if (!NetProtocol::DecodeModSyncErrorPayload(AsBytes(payload), error)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "malformed ModSyncError", nowUs, false);
				return;
			}
			if (SyncSessionId != 0 && error.SessionId != SyncSessionId) {
				RTE::NetLog::Instance().LogFields(0, "mod_sync_stray", {{"type", "ErrorSessionMismatch"}});
				return; // Ignore stale/mismatched-session host errors while an active sync session is established.
			}
			const std::string detail = std::string(NetProtocol::ModSyncErrorCodeName(error.Code)) + (error.Detail.empty() ? std::string() : (": " + error.Detail));
			const NetProtocol::ModSyncErrorCode code = error.Code == NetProtocol::ModSyncErrorCode::None ? NetProtocol::ModSyncErrorCode::InternalError : error.Code;
			FailClientModSync(code, detail, nowUs, false);
		}

		void HandleClientSyncResult(const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncResultMessage result;
			if (!NetProtocol::DecodeModSyncResultPayload(AsBytes(payload), result)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::BadRequest, "malformed ModSyncResult", nowUs, false);
				return;
			}
			if (result.SessionId != SyncSessionId) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::SessionMismatch, "SyncResult session mismatch", nowUs, false);
				return;
			}
			if (SyncState != ModSyncState::Installing || !SyncWaitingForResult) {
				return;
			}
			SyncWaitingForResult = false;
			if (result.Result == static_cast<uint8_t>(NetProtocol::ModSyncResultCode::RestartRequired)) {
				SyncState = ModSyncState::CompletedRestartRequired;
				SyncRestartRequired = true;
				SyncStatusText = result.Detail.empty() ? "Mods installed; restart and rejoin" : result.Detail;
				RTE::NetLog::Instance().LogFields(0, "mod_sync_result_restart", {{"session", std::to_string(SyncSessionId)}});
			} else {
				SyncState = ModSyncState::Failed;
				SyncErrorDetail = result.Detail.empty() ? "host reported sync failure" : result.Detail;
				SyncStatusText = "Mod sync failed: " + SyncErrorDetail;
				RTE::NetLog::Instance().LogFields(0, "mod_sync_result_failed", {{"detail", SyncErrorDetail}});
			}
			SyncLastActivityUs = nowUs;
		}

		void HandleClientSyncProgress(const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::ModSyncProgressMessage progress;
			if (!NetProtocol::DecodeModSyncProgressPayload(AsBytes(payload), progress)) {
				return;
			}
			if (progress.SessionId == SyncSessionId) {
				SyncFilesVerified = progress.FilesVerified;
				SyncBytesVerified = progress.BytesVerified;
				TouchClientSync(nowUs);
			}
		}

		void CompleteClientSync(uint64_t nowUs) {
			if (SyncStagingBegun) {
				SyncStaging.Cleanup();
				SyncStagingBegun = false;
			}
			std::string installedList;
			for (const std::string& moduleName: SyncInstalledModules) {
				if (!installedList.empty()) {
					installedList += ", ";
				}
				installedList += moduleName;
			}
			// Remember prior disabled settings so a manifest failure never leaves mods enabled/persisted.
			const auto previousDisabledMap = g_SettingsMan.GetDisabledModsMap();
			for (const std::string& moduleName: SyncInstalledModules) {
				g_SettingsMan.EnableMod(moduleName); // In-memory only until manifest refresh validates.
			}
			// Refresh the manifest (metadata cache reuses unchanged official modules and hashes the new mod).
			LocalManifestReady = false;
			LocalManifestFailed = false;
			EnsureLocalManifest(false);
			auto restoreSettings = [&]() {
				g_SettingsMan.GetDisabledModsMap() = previousDisabledMap;
			};
			if (!LocalManifestReady || LocalManifestFailed || !LocalManifestError.empty()) {
				restoreSettings();
				const std::string detail = "manifest refresh failed after installing mods (" + installedList + "): " + (LocalManifestError.empty() ? std::string("manifest computation failed") : LocalManifestError) + "; installed files remain under Mods/ and were not enabled or persisted";
				FailClientModSync(NetProtocol::ModSyncErrorCode::InternalError, detail, nowUs);
				return;
			}
			for (const ClientSyncModule& module: SyncModules) {
				if (!module.Accepted || !module.Installed) {
					continue;
				}
				const ModManifest::ModuleRecord* installedModule = ModManifest::FindModule(LocalManifest, module.Offer.Name, ModManifest::ModuleKind::User);
				if (installedModule == nullptr || !Sha256::Equal(installedModule->Digest, module.Offer.Digest)) {
					restoreSettings();
					const std::string detail = "manifest validation failed after installing mods (" + installedList + "): installed module missing or digest mismatch; installed files remain under Mods/ and were not enabled or persisted";
					FailClientModSync(NetProtocol::ModSyncErrorCode::DigestMismatch, detail, nowUs);
					return;
				}
			}
			if (!Sha256::Equal(LocalManifest.Digest, SyncHostManifestDigest)) {
				restoreSettings();
				const std::string detail = "manifest still differs from host after installing mods (" + installedList + "); installed files remain under Mods/ and were not enabled or persisted";
				FailClientModSync(NetProtocol::ModSyncErrorCode::DigestMismatch, detail, nowUs);
				return;
			}
			// Manifest validated: persist enabled state only now.
			g_SettingsMan.UpdateSettingsFile();
			NetProtocol::ModSyncCompleteMessage complete;
			complete.SessionId = SyncSessionId;
			complete.Result = 0;
			complete.NewManifestDigest = LocalManifest.Digest;
			complete.Detail = "mods installed; restart and rejoin";
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeModSyncCompletePayload(complete, payload) || !SendClientControlMessage(NetProtocol::MessageType::ModSyncComplete, payload)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::InternalError, "failed to send SyncComplete after installing mods (" + installedList + "); mods remain installed/enabled; restart and rejoin", nowUs);
				return;
			}
			SyncState = ModSyncState::Installing;
			SyncWaitingForResult = true;
			SyncResultDeadlineUs = nowUs + 15000000ULL;
			SyncStatusText = "Mods installed; restart and rejoin";
			SyncFilesVerified = SyncFilesCompleted;
			SyncBytesVerified = SyncBytesCompleted;
			SyncLastActivityUs = nowUs;
			RTE::NetLog::Instance().LogFields(0, "mod_sync_installed", {{"modules", std::to_string(SyncInstalledModules.size())}, {"files", std::to_string(SyncFilesCompleted)}, {"bytes", std::to_string(SyncBytesCompleted)}, {"digest", ShortHexText(LocalManifestHex, 16)}});
		}

		void FinalizeClientModule(size_t moduleIndex, uint64_t nowUs) {
			if (moduleIndex >= SyncModules.size()) {
				return;
			}
			ClientSyncModule& module = SyncModules[moduleIndex];
			ModSync::InstallResult result = ModSync::InstallResult::Failed;
			std::string installError;
			if (!SyncStaging.FinalizeModule(module.Offer.Name, module.Offer.Digest, module.OverwriteConsent, result, installError)) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::InstallFailed, installError, nowUs);
				return;
			}
			if (result == ModSync::InstallResult::RequiresOverwriteConsent) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::ConsentRequired, "overwrite consent required", nowUs);
				return;
			}
			if (result == ModSync::InstallResult::Failed) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::InstallFailed, "module install failed", nowUs);
				return;
			}
			module.Installed = true;
			SyncInstalledModules.push_back(module.Offer.Name);
			RTE::NetLog::Instance().LogFields(0, "mod_sync_module_installed", {{"module", module.Offer.Name}, {"result", result == ModSync::InstallResult::OkSameContent ? "same" : "installed"}});
			bool allDone = true;
			for (const ClientSyncModule& candidate: SyncModules) {
				if (candidate.Accepted && !candidate.Installed) {
					allDone = false;
					break;
				}
			}
			if (allDone) {
				CompleteClientSync(nowUs);
				return;
			}
			for (size_t index = 0; index < SyncModules.size(); ++index) {
				if (SyncModules[index].Accepted && !SyncModules[index].Installed) {
					SyncCurrentModuleIndex = index;
					SyncCurrentFileIndex = 0;
					SyncCurrentFileOffset = 0;
					SyncAwaitingChunk = false;
					break;
				}
			}
		}

		void DriveClientModSync(uint64_t nowUs) {
			if (SyncIsHost) {
				return;
			}
			if (SyncState == ModSyncState::Installing && SyncWaitingForResult) {
				if (SyncResultDeadlineUs != 0 && nowUs > SyncResultDeadlineUs) {
					SyncWaitingForResult = false;
					SyncState = ModSyncState::CompletedRestartRequired;
					SyncRestartRequired = true;
					if (SyncStatusText.empty()) {
						SyncStatusText = "Mods installed; restart and rejoin";
					}
					RTE::NetLog::Instance().LogFields(0, "mod_sync_result_timeout", {{"detail", "mods installed; host result not received"}});
				}
				return;
			}
			if (SyncState == ModSyncState::OfferPending) {
				if (ClientAwaitingConsentDecision() && SyncLastActivityUs != 0 && nowUs > SyncLastActivityUs && nowUs - SyncLastActivityUs > NetProtocol::c_ModSyncConsentTimeoutMs * 1000ULL) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::Timeout, "mod sync consent timeout", nowUs);
				}
				return;
			}
			if (SyncState != ModSyncState::Transferring) {
				return;
			}
			if (SyncLastActivityUs != 0 && nowUs > SyncLastActivityUs && nowUs - SyncLastActivityUs > NetProtocol::c_ModSyncIdleTimeoutMs * 1000ULL) {
				FailClientModSync(NetProtocol::ModSyncErrorCode::Timeout, "mod sync timeout", nowUs);
				return;
			}
			size_t moduleIndex = SyncModules.size();
			for (size_t index = 0; index < SyncModules.size(); ++index) {
				if (SyncModules[index].Accepted && !SyncModules[index].Installed) {
					if (!SyncModules[index].FilesReceived) {
						return; // Waiting for the host file list for this module.
					}
					moduleIndex = index;
					break;
				}
			}
			if (moduleIndex >= SyncModules.size()) {
				return;
			}
			if (moduleIndex != SyncCurrentModuleIndex || !SyncModules[moduleIndex].Prepared) {
				SyncCurrentModuleIndex = moduleIndex;
				ClientSyncModule& module = SyncModules[moduleIndex];
				if (!SyncStagingBegun) {
					UpdateSyncModsRoot();
					std::string beginError;
					if (!SyncStaging.Begin(SyncModsRoot, SyncSessionId, beginError)) {
						FailClientModSync(NetProtocol::ModSyncErrorCode::InstallFailed, beginError, nowUs);
						return;
					}
					SyncStagingBegun = true;
				}
				std::string prepareError;
				if (!SyncStaging.PrepareModule(module.Offer.Name, prepareError)) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::BadPath, prepareError, nowUs);
					return;
				}
				for (const NetProtocol::ModSyncFileEntry& file: module.Files) {
					if (!SyncStaging.PrepareFile(module.Offer.Name, file.Path, file.Size, file.Hash, prepareError)) {
						FailClientModSync(NetProtocol::ModSyncErrorCode::BadPath, prepareError, nowUs);
						return;
					}
				}
				module.Prepared = true;
				SyncCurrentFileIndex = 0;
				SyncCurrentFileOffset = 0;
				SyncAwaitingChunk = false;
			}
			ClientSyncModule& module = SyncModules[SyncCurrentModuleIndex];
			if (SyncAwaitingChunk) {
				if (SyncCurrentFileIndex < module.Files.size() && nowUs >= SyncAwaitingChunkSentUs && nowUs - SyncAwaitingChunkSentUs >= 500000ULL) {
					const NetProtocol::ModSyncFileEntry& file = module.Files[SyncCurrentFileIndex];
					if (SendClientChunkRequest(module, file, SyncAwaitingChunkOffset, SyncAwaitingChunkLength)) {
						SyncAwaitingChunkSentUs = nowUs;
					}
				}
				return;
			}
			while (SyncCurrentFileIndex < module.Files.size() && SyncStaging.IsFileComplete(module.Offer.Name, module.Files[SyncCurrentFileIndex].Path)) {
				++SyncCurrentFileIndex;
				SyncCurrentFileOffset = 0;
			}
			if (SyncCurrentFileIndex >= module.Files.size()) {
				FinalizeClientModule(SyncCurrentModuleIndex, nowUs);
				return;
			}
			const NetProtocol::ModSyncFileEntry& file = module.Files[SyncCurrentFileIndex];
			if (SyncCurrentFileOffset >= file.Size) {
				std::string finishError;
				if (!SyncStaging.FinishFile(module.Offer.Name, file.Path, finishError)) {
					FailClientModSync(NetProtocol::ModSyncErrorCode::FileHashMismatch, finishError, nowUs);
					return;
				}
				SendClientFileComplete(module, file);
				++SyncFilesCompleted;
				SyncFilesVerified = SyncFilesCompleted;
				++SyncCurrentFileIndex;
				SyncCurrentFileOffset = 0;
				return;
			}
			const uint32_t length = static_cast<uint32_t>(std::min<uint64_t>(NetProtocol::c_MaxSyncChunkBytes, file.Size - SyncCurrentFileOffset));
			if (length == 0) {
				return;
			}
			if (!SendClientChunkRequest(module, file, SyncCurrentFileOffset, length)) {
				return;
			}
			SyncAwaitingChunk = true;
			SyncAwaitingChunkOffset = SyncCurrentFileOffset;
			SyncAwaitingChunkLength = length;
			SyncAwaitingChunkSentUs = nowUs;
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
				LobbyStateMessage.PasswordRequired = !Config.Password.empty();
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
			// TotalSlots = logical slots (2..16); MaxPlayers = desired human peers incl. host (2..TotalSlots).
			// Phase 6 GUI hosts keep legacy behavior (TotalSlots unset -> MaxPlayers == Slots).
			LobbyStateMessage.TotalSlots = std::clamp<uint8_t>(Config.Slots, 2, NetProtocol::c_MaxPlayers);
			LobbyStateMessage.MaxPlayers = std::clamp<uint8_t>(Config.Humans, 2, LobbyStateMessage.TotalSlots);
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
			RTE::NetLog::Instance().LogFields(0, "lobby_roster", {{"action", "join"}, {"slot", std::to_string(peer.Slot)}, {"revision", std::to_string(LobbyStateMessage.Revision)}});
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
			RTE::NetLog::Instance().LogFields(0, "lobby_roster", {{"action", "leave"}, {"slot", std::to_string(slot)}, {"revision", std::to_string(LobbyStateMessage.Revision)}});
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

		/// Returns an empty string when the local LuaMan threaded Lua state count matches what a network match requires,
		/// otherwise a visible error detail explaining how to reset the local settings instead of aborting at activity start.
		std::string LocalLuaStateCountError(int requiredLuaStates) const {
			if (!g_LuaMan.IsInitialized()) {
				return std::string();
			}
			const int expectedLuaStates = LuaMan::GetClampedLuaStateCount(requiredLuaStates >= 0 ? requiredLuaStates : SimConfig::c_DeterministicLuaStateCount);
			const int localLuaStates = static_cast<int>(g_LuaMan.GetThreadedScriptStates().size());
			if (localLuaStates == expectedLuaStates) {
				return std::string();
			}
			return "network matches require " + std::to_string(expectedLuaStates) + " threaded Lua states but LuaMan initialized " + std::to_string(localLuaStates) + "; reset NumberOfLuaStatesOverride to -1 and disable Lua debugging";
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
			response.Flags = !Config.Password.empty() ? 0x01 : 0x00;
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
			EnsureLocalManifest(false);
			if (!LocalManifestReady || LocalManifestFailed) {
				return; // Fail closed: never advertise a zero/placeholder manifest digest.
			}
			response.ModManifestDigest = LocalManifest.Digest;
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
			if (peer.Slot >= NetProtocol::c_MaxPlayers) {
				return;
			}
			if (!ChatLimiters[peer.Slot].Consume(nowUs, 1)) {
				++RateLimitedMessages;
				RTE::NetLog::Instance().LogFields(NextSimTick, "rate_limit", {{"slot", std::to_string(peer.Slot)}, {"kind", "chat"}});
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

		void LogState(const char* side, const char* state) {
			RTE::NetLog::Instance().LogFields(NextSimTick, "state", {{"side", side}, {"state", state}});
		}

		void SetFatal(const std::string& detail) {
			const bool firstFailure = !FatalError;
			ZeroPassword(); // Fatal session failure must not keep a password in config memory.
			HostDiscoveryLockRequested = false;
			BrowserDiscoveryLockRequested = false;
			UpdateMulticastLock();
			if (firstFailure) {
				FatalError = true;
				ErrorDetail = detail;
				RTE::NetLog::Instance().LogFields(NextSimTick, "error", {{"kind", "fatal"}, {"detail", detail}});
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
			HostRttWaitStartUs = 0;
			PendingByTick.clear();
			HostReadyBundles.clear();
			RebroadcastBundles.clear();
			RebroadcastCacheBytes = 0;
			LastRebroadcastUs = 0;
			HostPendingOrders.clear();
			ClientPendingOrders.clear();
			SeenHostOrders.clear();
			NextOrderSequence = 1;
			NextClientRequestSequence = 1;
			AiControlledMask = 0;
			SurrenderedMask = 0;
			Paused = false;
			PauseSourceSlot = 0;
			PauseEffectiveTick = 0;
			MatchEnded = false;
			EndEffectiveTick = 0;
			HostGracePendingMask = 0;
			GraceTakeovers = 0;
			NackRequests = 0;
			NackRetransmits = 0;
			RateLimitedMessages = 0;
			LastClientNackUs = 0;
			ClientNackLimiter = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_NackRateBurst, NetProtocol::c_NackRatePerSecond);
			ClientOrderRequestLimiter = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_OrderRequestRateBurst, NetProtocol::c_OrderRequestRatePerSecond);
			ReplayBundles.clear();
			ReplayExpectedChecksums.clear();
			ReplaySlotOrders.clear();
			ReplayHasEndRecord = false;
			ReplayEndRecord = NetProtocol::InputLogEndRecord();
			ReplayLastBundleTick = 0;
			ReplayHasBundle = false;
			ReplayFinalHashChecked = 0;
			ReplayFinalHashMatched = false;
			ReplayFinished = false;
			ReplayMismatch = false;
			ReplayActive = false;
			ReplayError.clear();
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
			BytesSent = 0;
			BytesReceived = 0;
			MaxUdpPacketBytesSent = 0;
			MaxBundlePayloadBytesSent = 0;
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
			ResetClientSync();
			ClearModMismatchLines();
			SyncIsHost = false;
		}

		// ---- Phase 7 input log, replay, order barrier and AI takeover helpers ---------------------------

		void UpdateRosterSlotControl(uint8_t slot, uint8_t mode) {
			// Slot 0 (host) stays human; SlotControlOrder slot 0 is rejected by the protocol helpers too.
			if (slot == 0 || slot >= NetProtocol::c_MaxPlayers || slot >= TotalSlots || mode >= static_cast<uint8_t>(NetProtocol::SlotControlMode::Count)) {
				return;
			}
			const bool human = mode == static_cast<uint8_t>(NetProtocol::SlotControlMode::Human);
			NetRosterEntry& entry = Roster[slot];
			entry.Slot = slot;
			entry.Active = true;
			entry.Human = human;
			entry.ControlMode = mode;
			if (!human) {
				entry.Remote = false;
				std::string aiName;
				if (!NetProtocol::NormalizePlayerName("AI " + std::to_string(static_cast<int>(slot) + 1), aiName) || aiName.empty()) {
					aiName = "AI";
				}
				entry.PlayerName = aiName;
				AiControlledMask |= static_cast<uint16_t>(1U << slot);
			} else {
				entry.Remote = true;
				AiControlledMask &= static_cast<uint16_t>(~(1U << slot));
			}
			for (NetProtocol::RosterEntry& configEntry: StartConfig.Roster) {
				if (configEntry.Slot != slot) {
					continue;
				}
				configEntry.Active = true;
				configEntry.Human = human;
				if (!human) {
					configEntry.Remote = false;
					configEntry.PlayerName = entry.PlayerName;
				} else {
					configEntry.Remote = true;
				}
			}
			// Host slot 0 is invariant human; never synthesize a human bit that disagrees with StartConfig.Roster.
			HumanMask = NetProtocol::GetHumanSlotMask(StartConfig.Roster);
		}

		uint16_t ComputeRequiredOrderAckMask() const {
			uint16_t mask = 0;
			for (const HostPeer& peer: Clients) {
				if (!peer.RemoveRequested && peer.Slot < NetProtocol::c_MaxPlayers && peer.Conn && peer.Conn->IsEstablished() && !peer.LobbyRejectedAdmission) {
					mask |= static_cast<uint16_t>(1U << peer.Slot);
				}
			}
			return mask;
		}

		void BroadcastSlotControlOrder(const NetProtocol::SlotControlOrderMessage& order) {
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeSlotControlOrderPayload(order, payload)) {
				return;
			}
			for (HostPeer& peer: Clients) {
				if (peer.Conn && peer.Conn->IsEstablished() && !peer.LobbyRejectedAdmission) {
					peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::SlotControlOrder), payload);
				}
			}
		}

		void BroadcastMatchControlOrder(const NetProtocol::MatchControlOrderMessage& order) {
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeMatchControlOrderPayload(order, payload)) {
				return;
			}
			for (HostPeer& peer: Clients) {
				if (peer.Conn && peer.Conn->IsEstablished() && !peer.LobbyRejectedAdmission) {
					peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::MatchControlOrder), payload);
				}
			}
		}

		bool HostIssueSlotControlOrder(uint8_t slot, uint8_t mode, uint8_t reason, uint32_t effectiveTick) {
			if (SessionMode != Mode::Host || !MatchRunning || MatchEnded || slot == 0 || slot >= NetProtocol::c_MaxPlayers || slot >= TotalSlots) {
				return false;
			}
			if (mode >= static_cast<uint8_t>(NetProtocol::SlotControlMode::Count) || reason >= static_cast<uint8_t>(NetProtocol::SlotControlReason::Count)) {
				return false;
			}
			if (HostPendingOrders.size() >= NetProtocol::c_MaxPendingOrders) {
				return false;
			}
			NetProtocol::SlotControlOrderMessage message;
			message.EffectiveTick = effectiveTick;
			message.Slot = slot;
			message.Mode = mode;
			message.Reason = reason;
			message.Reserved = 0;
			message.OrderSequence = NextOrderSequence++;
			if (message.OrderSequence == 0) {
				message.OrderSequence = NextOrderSequence++;
			}
			PendingOrder pending;
			pending.IsSlotControl = true;
			pending.Sequence = message.OrderSequence;
			pending.EffectiveTick = effectiveTick;
			pending.Slot = slot;
			pending.Mode = mode;
			pending.Reason = reason;
			pending.RequiredMask = ComputeRequiredOrderAckMask();
			pending.AckMask = 0;
			pending.IssuedUs = NowUs();
			HostPendingOrders.push_back(pending);
			BroadcastSlotControlOrder(message);
			RTE::NetLog::Instance().LogFields(effectiveTick, "order_issued", {{"kind", "slot"}, {"slot", std::to_string(slot)}, {"mode", NetProtocol::SlotControlModeName(static_cast<NetProtocol::SlotControlMode>(mode))}, {"reason", std::to_string(reason)}, {"seq", std::to_string(message.OrderSequence)}, {"required", std::to_string(pending.RequiredMask)}});
			return true;
		}

		bool HostIssueMatchControlOrder(uint8_t action, uint8_t sourceSlot) {
			if (SessionMode != Mode::Host || !MatchRunning || MatchEnded || action >= static_cast<uint8_t>(NetProtocol::MatchControlAction::Count) || sourceSlot >= NetProtocol::c_MaxPlayers) {
				return false;
			}
			if (HostPendingOrders.size() >= NetProtocol::c_MaxPendingOrders) {
				return false;
			}
			const auto actionEnum = static_cast<NetProtocol::MatchControlAction>(action);
			if (actionEnum == NetProtocol::MatchControlAction::Pause && (Paused || HasPendingMatchAction(action))) {
				return false;
			}
			if (actionEnum == NetProtocol::MatchControlAction::Resume && (!Paused || HasPendingMatchAction(action))) {
				return false;
			}
			if (actionEnum == NetProtocol::MatchControlAction::Surrender && (SurrenderedMask & static_cast<uint16_t>(1U << sourceSlot)) != 0) {
				return false;
			}
			uint32_t effectiveTick = NextSimTick;
			const uint32_t skewMargin = std::max<uint32_t>(DelayTicks, NetProtocol::c_OrderEffectiveTickMarginTicks);
			if (actionEnum == NetProtocol::MatchControlAction::Pause) {
				effectiveTick = (Waiting || Paused) ? NextSimTick : NetProtocol::ComputeOrderEffectiveTick(std::max(NextSimTick, NextHostBundleTick), skewMargin);
			} else if (actionEnum == NetProtocol::MatchControlAction::End) {
				effectiveTick = (Paused || Waiting) ? NextSimTick : NetProtocol::ComputeOrderEffectiveTick(std::max(NextSimTick, NextHostBundleTick), skewMargin);
			}
			if (!Paused && !NetProtocol::IsOrderEffectiveTickInWindow(effectiveTick, NextSimTick)) {
				effectiveTick = NextSimTick;
			}
			NetProtocol::MatchControlOrderMessage message;
			message.EffectiveTick = effectiveTick;
			message.Action = action;
			message.SourceSlot = sourceSlot;
			message.Reserved = 0;
			message.Reserved2 = 0;
			message.OrderSequence = NextOrderSequence++;
			if (message.OrderSequence == 0) {
				message.OrderSequence = NextOrderSequence++;
			}
			PendingOrder pending;
			pending.IsSlotControl = false;
			pending.Sequence = message.OrderSequence;
			pending.EffectiveTick = effectiveTick;
			pending.Slot = sourceSlot;
			pending.Mode = action;
			pending.RequiredMask = ComputeRequiredOrderAckMask();
			pending.AckMask = 0;
			pending.IssuedUs = NowUs();
			HostPendingOrders.push_back(pending);
			BroadcastMatchControlOrder(message);
			RTE::NetLog::Instance().LogFields(effectiveTick, "order_issued", {{"kind", "match"}, {"action", NetProtocol::MatchControlActionName(actionEnum)}, {"source", std::to_string(sourceSlot)}, {"seq", std::to_string(message.OrderSequence)}, {"required", std::to_string(pending.RequiredMask)}});
			return true;
		}

		bool HasPendingMatchAction(uint8_t action) const {
			for (const PendingOrder& pending: HostPendingOrders) {
				if (!pending.IsSlotControl && pending.Mode == action) {
					return true;
				}
			}
			return false;
		}

		void ApplyHostOrder(const PendingOrder& pending) {
			if (pending.IsSlotControl) {
				const auto mode = static_cast<NetProtocol::SlotControlMode>(pending.Mode);
				UpdateRosterSlotControl(pending.Slot, pending.Mode);
				if (pending.Reason == static_cast<uint8_t>(NetProtocol::SlotControlReason::GraceTimeout)) {
					++GraceTakeovers;
				}
				RTE::NetLog::Instance().LogFields(NextSimTick, "slot_control", {{"slot", std::to_string(pending.Slot)}, {"mode", NetProtocol::SlotControlModeName(mode)}, {"reason", std::to_string(pending.Reason)}, {"humanMask", std::to_string(HumanMask)}});
				std::vector<uint8_t> payload;
				NetProtocol::SlotControlOrderMessage order;
				order.EffectiveTick = pending.EffectiveTick;
				order.Slot = pending.Slot;
				order.Mode = pending.Mode;
				order.Reason = pending.Reason;
				order.OrderSequence = pending.Sequence;
				if (NetProtocol::EncodeSlotControlOrderPayload(order, payload)) {
					AppendInputLogRecord(NetProtocol::InputLogRecordType::SlotControlOrder, payload);
				}
				return;
			}
			const auto action = static_cast<NetProtocol::MatchControlAction>(pending.Mode);
			bool recordOrder = true;
			bool endAction = false;
			switch (action) {
				case NetProtocol::MatchControlAction::Pause:
					Paused = true;
					PauseSourceSlot = pending.Slot;
					PauseEffectiveTick = pending.EffectiveTick;
					RTE::NetLog::Instance().LogFields(pending.EffectiveTick, "pause", {{"source", std::to_string(pending.Slot)}, {"seq", std::to_string(pending.Sequence)}});
					break;
				case NetProtocol::MatchControlAction::Resume:
					Paused = false;
					RTE::NetLog::Instance().LogFields(pending.EffectiveTick, "resume", {{"source", std::to_string(pending.Slot)}, {"seq", std::to_string(pending.Sequence)}});
					break;
				case NetProtocol::MatchControlAction::Surrender:
					if (pending.Slot < NetProtocol::c_MaxPlayers) {
						SurrenderedMask |= static_cast<uint16_t>(1U << pending.Slot);
					}
					RTE::NetLog::Instance().LogFields(pending.EffectiveTick, "surrender", {{"slot", std::to_string(pending.Slot)}, {"seq", std::to_string(pending.Sequence)}});
					break;
				case NetProtocol::MatchControlAction::End:
					MatchEnded = true;
					EndEffectiveTick = pending.EffectiveTick;
					MatchRunning = false;
					Paused = false;
					TickInProgress = false;
					Waiting = false;
					WaitingSlotMask = 0;
					RTE::NetLog::Instance().LogFields(pending.EffectiveTick, "match_end", {{"source", std::to_string(pending.Slot)}, {"seq", std::to_string(pending.Sequence)}});
					endAction = true;
					break;
				default:
					break;
			}
			if (recordOrder) {
				std::vector<uint8_t> payload;
				NetProtocol::MatchControlOrderMessage order;
				order.EffectiveTick = pending.EffectiveTick;
				order.Action = pending.Mode;
				order.SourceSlot = pending.Slot;
				order.OrderSequence = pending.Sequence;
				if (NetProtocol::EncodeMatchControlOrderPayload(order, payload)) {
					AppendInputLogRecord(NetProtocol::InputLogRecordType::MatchControlOrder, payload);
				}
			}
			if (endAction) {
				StopInputLogRecordingInternal();
			}
		}

		void ApplyHostPendingOrders(uint64_t nowUs) {
			const uint16_t connectedMask = ComputeRequiredOrderAckMask();
			for (auto it = HostPendingOrders.begin(); it != HostPendingOrders.end();) {
				it->RequiredMask = static_cast<uint16_t>(it->RequiredMask & connectedMask);
				const uint64_t elapsedUs = nowUs >= it->IssuedUs ? nowUs - it->IssuedUs : 0ULL;
				const NetProtocol::OrderBarrierDecision barrier = NetProtocol::EvaluateOrderBarrier(it->AckMask, it->RequiredMask, elapsedUs, NetProtocol::c_OrderBarrierTimeoutMs);
				if (barrier == NetProtocol::OrderBarrierDecision::Timeout) {
					// Never proceed while a required peer has not acked: the host would change HumanMask while a
					// slow peer still uses the old one. Drop non-acking connected peers from the barrier; the
					// order applies on a later poll only after the remaining required peers have acked.
					const uint16_t missing = static_cast<uint16_t>(it->RequiredMask & static_cast<uint16_t>(~it->AckMask));
					if (!it->TimeoutLogged) {
						it->TimeoutLogged = true;
						RTE::NetLog::Instance().LogFields(it->EffectiveTick, "order_barrier_timeout", {{"seq", std::to_string(it->Sequence)}, {"acked", std::to_string(it->AckMask)}, {"required", std::to_string(it->RequiredMask)}, {"missing", std::to_string(missing)}});
					}
					for (HostPeer& peer: Clients) {
						if (peer.Slot < NetProtocol::c_MaxPlayers && (missing & static_cast<uint16_t>(1U << peer.Slot)) != 0) {
							RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "order barrier timeout");
						}
					}
					++it;
					continue;
				}
				if (barrier == NetProtocol::OrderBarrierDecision::Apply && NextSimTick >= it->EffectiveTick) {
					const PendingOrder pending = *it;
					it = HostPendingOrders.erase(it);
					ApplyHostOrder(pending);
					if (!MatchRunning) {
						break;
					}
					continue;
				}
				++it;
			}
		}

		bool IsHostTickBlockedByPendingOrder(uint32_t tick) const {
			for (const PendingOrder& pending: HostPendingOrders) {
				if (tick >= pending.EffectiveTick) {
					return true;
				}
			}
			return false;
		}

		void ApplyClientOrder(const ClientPendingOrder& order) {
			if (order.IsSlotControl) {
				UpdateRosterSlotControl(order.Slot, order.Mode);
				RTE::NetLog::Instance().LogFields(order.EffectiveTick, "slot_control", {{"slot", std::to_string(order.Slot)}, {"mode", NetProtocol::SlotControlModeName(static_cast<NetProtocol::SlotControlMode>(order.Mode))}, {"seq", std::to_string(order.Sequence)}, {"humanMask", std::to_string(HumanMask)}});
				return;
			}
			const auto action = static_cast<NetProtocol::MatchControlAction>(order.Mode);
			switch (action) {
				case NetProtocol::MatchControlAction::Pause:
					Paused = true;
					PauseSourceSlot = order.Slot;
					PauseEffectiveTick = order.EffectiveTick;
					RTE::NetLog::Instance().LogFields(order.EffectiveTick, "pause", {{"source", std::to_string(order.Slot)}, {"seq", std::to_string(order.Sequence)}});
					break;
				case NetProtocol::MatchControlAction::Resume:
					Paused = false;
					RTE::NetLog::Instance().LogFields(order.EffectiveTick, "resume", {{"source", std::to_string(order.Slot)}, {"seq", std::to_string(order.Sequence)}});
					break;
				case NetProtocol::MatchControlAction::Surrender:
					if (order.Slot < NetProtocol::c_MaxPlayers) {
						SurrenderedMask |= static_cast<uint16_t>(1U << order.Slot);
					}
					RTE::NetLog::Instance().LogFields(order.EffectiveTick, "surrender", {{"slot", std::to_string(order.Slot)}, {"seq", std::to_string(order.Sequence)}});
					break;
				case NetProtocol::MatchControlAction::End:
					MatchEnded = true;
					EndEffectiveTick = order.EffectiveTick;
					MatchRunning = false;
					Paused = false;
					TickInProgress = false;
					Waiting = false;
					WaitingSlotMask = 0;
					RTE::NetLog::Instance().LogFields(order.EffectiveTick, "match_end", {{"source", std::to_string(order.Slot)}, {"seq", std::to_string(order.Sequence)}});
					break;
				default:
					break;
			}
		}

		void ApplyClientOrdersDue() {
			if (SessionMode != Mode::Client || ClientPendingOrders.empty()) {
				return;
			}
			for (auto it = ClientPendingOrders.begin(); it != ClientPendingOrders.end();) {
				if (NextSimTick >= it->EffectiveTick) {
					const ClientPendingOrder order = *it;
					it = ClientPendingOrders.erase(it);
					ApplyClientOrder(order);
					if (MatchEnded) {
						break;
					}
					continue;
				}
				++it;
			}
		}

		bool ClientHasQueuedEndOrder() const {
			if (MatchEnded) {
				return true;
			}
			for (const ClientPendingOrder& order: ClientPendingOrders) {
				if (!order.IsSlotControl && order.Mode == static_cast<uint8_t>(NetProtocol::MatchControlAction::End)) {
					return true;
				}
			}
			return false;
		}

		/// A received (queued) End order is a clean terminal even if the host closed the TCP connection before the
		/// client reached its effective tick; apply it now instead of misclassifying the close as host loss.
		void ApplyClientQueuedEndNow() {
			if (MatchEnded) {
				return;
			}
			for (auto it = ClientPendingOrders.begin(); it != ClientPendingOrders.end(); ++it) {
				if (!it->IsSlotControl && it->Mode == static_cast<uint8_t>(NetProtocol::MatchControlAction::End)) {
					const ClientPendingOrder order = *it;
					ClientPendingOrders.erase(it);
					ApplyClientOrder(order);
					return;
				}
			}
		}

		void ApplyReplaySlotOrdersDue() {
			for (auto it = ReplaySlotOrders.begin(); it != ReplaySlotOrders.end();) {
				if (NextSimTick >= it->EffectiveTick) {
					const ClientPendingOrder order = *it;
					it = ReplaySlotOrders.erase(it);
					UpdateRosterSlotControl(order.Slot, order.Mode);
					RTE::NetLog::Instance().LogFields(order.EffectiveTick, "slot_control", {{"slot", std::to_string(order.Slot)}, {"mode", NetProtocol::SlotControlModeName(static_cast<NetProtocol::SlotControlMode>(order.Mode))}, {"seq", std::to_string(order.Sequence)}, {"replay", "1"}});
					continue;
				}
				++it;
			}
		}

		void SendOrderAckToHost(const NetProtocol::OrderAckMessage& ack) {
			if (SessionMode != Mode::Client || !ClientConnection || !ClientConnection->IsEstablished()) {
				return;
			}
			std::vector<uint8_t> payload;
			if (NetProtocol::EncodeOrderAckPayload(ack, payload)) {
				ClientConnection->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::OrderAck), payload);
			}
		}

		bool HandleHostOrderAck(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::OrderAckMessage ack;
			if (!NetProtocol::DecodeOrderAckPayload(AsBytes(payload), ack) || ack.Slot != peer.Slot) {
				RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "invalid OrderAck");
				return false;
			}
			for (PendingOrder& pending: HostPendingOrders) {
				if (pending.Sequence != ack.OrderSequence) {
					continue;
				}
				const bool kindMatches = (ack.Kind == static_cast<uint8_t>(NetProtocol::OrderKind::SlotControl)) == pending.IsSlotControl;
				if (kindMatches) {
					pending.AckMask |= static_cast<uint16_t>(1U << peer.Slot);
					RTE::NetLog::Instance().LogFields(pending.EffectiveTick, "order_ack", {{"seq", std::to_string(pending.Sequence)}, {"slot", std::to_string(peer.Slot)}});
				}
				break;
			}
			(void)nowUs;
			return true;
		}

		bool HandleHostBundleNack(HostPeer& peer, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			NetProtocol::BundleNackMessage nack;
			if (!NetProtocol::DecodeBundleNackPayload(AsBytes(payload), nack) || nack.Slot != peer.Slot) {
				RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "invalid BundleNack");
				return false;
			}
			if (!peer.NackLimiter.Consume(nowUs, 1)) {
				++RateLimitedMessages;
				if (!peer.LoggedRateLimit) {
					peer.LoggedRateLimit = true;
					RTE::NetLog::Instance().LogFields(NextSimTick, "rate_limit", {{"slot", std::to_string(peer.Slot)}, {"kind", "nack"}});
				}
				return true;
			}
			for (uint32_t tick = nack.FirstTick; tick <= nack.LastTick; ++tick) {
				auto it = RebroadcastBundles.find(tick);
				if (it != RebroadcastBundles.end()) {
					if (SendBundleToPeer(peer, it->second)) {
						++NackRetransmits;
					}
				}
				if (tick == nack.LastTick) {
					break;
				}
			}
			RTE::NetLog::Instance().LogFields(NextSimTick, "nack_retransmit", {{"slot", std::to_string(peer.Slot)}, {"first", std::to_string(nack.FirstTick)}, {"last", std::to_string(nack.LastTick)}});
			return true;
		}

		bool EncodeInputPacketForConnection(NetConnection& conn, const NetProtocol::InputBundle& bundle, const std::vector<uint8_t>& payload, uint32_t sessionToken, std::vector<uint8_t>& outPacket) {
			if (conn.IsSecureControlActive()) {
				uint8_t mac[NetProtocol::c_SecureUdpMacBytes] = {};
				if (!conn.ComputeOutboundUdpMac(bundle.Tick, payload.data(), payload.size(), mac)) {
					return false;
				}
				std::vector<uint8_t> securePayload;
				if (!NetProtocol::EncodeSecureInputPayload(conn.GetOutboundUdpDirection(), conn.GetAssignedSlot(), bundle.Tick, mac, payload.data(), payload.size(), securePayload)) {
					return false;
				}
				return NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacketSecure), sessionToken, securePayload.data(), securePayload.size(), outPacket);
			}
			return NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), sessionToken, payload.data(), payload.size(), outPacket);
		}

		bool SendBundleToPeer(HostPeer& peer, const NetProtocol::InputBundle& bundle) {
			if (!peer.Conn || !peer.Conn->IsEstablished() || !peer.UdpPeer.IsValid()) {
				return false;
			}
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeInputBundlePayload(bundle, payload)) {
				return false;
			}
			std::vector<uint8_t> packet;
			if (!EncodeInputPacketForConnection(*peer.Conn, bundle, payload, peer.Conn->GetSessionToken(), packet)) {
				return false;
			}
			MaxUdpPacketBytesSent = std::max(MaxUdpPacketBytesSent, static_cast<uint32_t>(packet.size()));
			MaxBundlePayloadBytesSent = std::max(MaxBundlePayloadBytesSent, static_cast<uint32_t>(payload.size()));
			size_t sent = 0;
			const NetSocket::IoStatus status = UdpSocket.SendTo(packet.data(), packet.size(), peer.UdpPeer, sent);
			if (status == NetSocket::IoStatus::Ok && sent == packet.size()) {
				BytesSent += packet.size();
				return true;
			}
			return false;
		}

		void SendClientBundleNack(uint64_t nowUs) {
			if (SessionMode != Mode::Client || !ClientConnection || !ClientConnection->IsEstablished() || !MatchRunning || Paused || MatchEnded) {
				return;
			}
			if (!ClientNackLimiter.Consume(nowUs, 1)) {
				++RateLimitedMessages;
				return;
			}
			NetProtocol::BundleNackMessage nack;
			nack.FirstTick = NextSimTick;
			const uint32_t span = static_cast<uint32_t>(DelayTicks) + 2;
			nack.LastTick = NextSimTick + span;
			nack.Slot = LocalSlot;
			nack.Reserved = 0;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeBundleNackPayload(nack, payload)) {
				return;
			}
			if (ClientConnection->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::BundleNack), payload)) {
				LastClientNackUs = nowUs;
				++NackRequests;
				RTE::NetLog::Instance().LogFields(NextSimTick, "nack_request", {{"first", std::to_string(nack.FirstTick)}, {"last", std::to_string(nack.LastTick)}});
			}
		}

		void FlushInputLogChunk() {
			if (InputLogPending.empty() || !InputLogRecording) {
				return;
			}
			std::vector<uint8_t> compressed;
			const bool canCompress = NetProtocol::CompressInputLogChunkRle(InputLogPending.data(), InputLogPending.size(), compressed) && compressed.size() < InputLogPending.size();
			const std::vector<uint8_t>& stored = canCompress ? compressed : InputLogPending;
			std::vector<uint8_t> header;
			if (!NetProtocol::EncodeInputLogChunkHeader(canCompress, static_cast<uint32_t>(InputLogPending.size()), static_cast<uint32_t>(stored.size()), header)) {
				InputLogFailed = true;
				return;
			}
			if (InputLogBytes + header.size() + stored.size() > NetProtocol::c_InputLogMaxFileBytes) {
				InputLogFailed = true;
				RTE::NetLog::Instance().Log(NextSimTick, "input_log_limit", "reason=max_file_bytes");
				return;
			}
			if (!InputLogFile.is_open()) {
				InputLogFailed = true;
				return;
			}
			InputLogFile.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
			InputLogFile.write(reinterpret_cast<const char*>(stored.data()), static_cast<std::streamsize>(stored.size()));
			if (!InputLogFile) {
				InputLogFailed = true;
				return;
			}
			InputLogBytes += header.size() + stored.size();
			InputLogPending.clear();
		}

		void AppendInputLogRecord(NetProtocol::InputLogRecordType type, const std::vector<uint8_t>& payload) {
			if (!InputLogRecording || InputLogFailed) {
				return;
			}
			// Reserve one record slot for the terminating End record so a full log stays parseable within the cap.
			if (InputLogRecords >= NetProtocol::c_MaxInputLogRecords - 1) {
				InputLogFailed = true;
				RTE::NetLog::Instance().Log(NextSimTick, "input_log_limit", "reason=max_records");
				return;
			}
			std::vector<uint8_t> record;
			if (!NetProtocol::EncodeInputLogRecord(type, payload.data(), payload.size(), record)) {
				return;
			}
			if (record.size() > NetProtocol::c_InputLogMaxChunkUncompressedBytes) {
				return;
			}
			if (!InputLogPending.empty() && InputLogPending.size() + record.size() > NetProtocol::c_InputLogMaxChunkUncompressedBytes) {
				FlushInputLogChunk();
				if (InputLogFailed) {
					return;
				}
			}
			InputLogPending.insert(InputLogPending.end(), record.begin(), record.end());
			++InputLogRecords;
		}

		bool StartInputLogRecordingInternal(const std::string& path) {
			StopInputLogRecordingInternal();
			if (path.empty() || !HasStartConfig) {
				return false;
			}
			InputLogPath = path;
			InputLogFile.open(path, std::ios::out | std::ios::trunc | std::ios::binary);
			if (!InputLogFile.is_open()) {
				InputLogPath.clear();
				return false;
			}
			NetProtocol::InputLogHeader header;
			header.StartConfig = StartConfig;
			header.TotalTicks = 0;
			std::vector<uint8_t> headerBytes;
			if (!NetProtocol::EncodeInputLogHeader(header, headerBytes) || headerBytes.size() > NetProtocol::c_InputLogMaxFileBytes) {
				InputLogFile.close();
				InputLogPath.clear();
				return false;
			}
			InputLogFile.write(reinterpret_cast<const char*>(headerBytes.data()), static_cast<std::streamsize>(headerBytes.size()));
			if (!InputLogFile) {
				InputLogFile.close();
				InputLogPath.clear();
				return false;
			}
			InputLogPending.clear();
			InputLogRecording = true;
			InputLogFailed = false;
			InputLogRecords = 0;
			InputLogBytes = headerBytes.size();
			InputLogTicks = 0;
			RTE::NetLog::Instance().LogFields(NextSimTick, "input_log_start", {{"bytes", std::to_string(headerBytes.size())}});
			return true;
		}

		void StopInputLogRecordingInternal() {
			if (!InputLogRecording && !InputLogFile.is_open()) {
				return;
			}
			if (InputLogRecording && InputLogRecords < NetProtocol::c_MaxInputLogRecords) {
				// Best-effort terminating End record (also for a partial log stopped at an I/O/limit failure) so
				// parsers see an explicit final tick/hash; the write is bounded by the same file-size cap.
				NetProtocol::InputLogEndRecord endRecord;
				endRecord.FinalTick = CompletedSimTicks;
				endRecord.FinalHash = DeterminismChecker::ComputeSimStateHash(true);
				std::vector<uint8_t> payload;
				std::vector<uint8_t> record;
				if (NetProtocol::EncodeInputLogEndRecord(endRecord, payload) && NetProtocol::EncodeInputLogRecord(NetProtocol::InputLogRecordType::End, payload.data(), payload.size(), record) && record.size() <= NetProtocol::c_InputLogMaxChunkUncompressedBytes) {
					if (!InputLogPending.empty() && InputLogPending.size() + record.size() > NetProtocol::c_InputLogMaxChunkUncompressedBytes) {
						FlushInputLogChunk();
					}
					if (InputLogPending.size() + record.size() <= NetProtocol::c_InputLogMaxChunkUncompressedBytes) {
						InputLogPending.insert(InputLogPending.end(), record.begin(), record.end());
						++InputLogRecords;
						const bool wasFailed = InputLogFailed;
						InputLogFailed = false; // allow the terminating End chunk to flush if the byte budget permits
						FlushInputLogChunk();
						InputLogFailed = InputLogFailed || wasFailed;
					}
				}
			}
			if (InputLogFile.is_open()) {
				InputLogFile.flush();
				InputLogFile.close();
			}
			if (InputLogRecording) {
				RTE::NetLog::Instance().LogFields(CompletedSimTicks, "input_log_stop", {{"records", std::to_string(InputLogRecords)}, {"bytes", std::to_string(InputLogBytes)}, {"failed", InputLogFailed ? "1" : "0"}});
			}
			InputLogRecording = false;
			InputLogPending.clear();
		}

		void ApplyStartConfigToRoster(const NetProtocol::StartConfigMessage& config) {
			StartConfig = config;
			TotalSlots = config.TotalSlots;
			DelayTicks = config.DelayTicks;
			HumanMask = NetProtocol::GetHumanSlotMask(config.Roster);
			for (uint8_t slot = 0; slot < NetProtocol::c_MaxPlayers; ++slot) {
				Roster[slot] = NetRosterEntry();
			}
			bool haveHuman = false;
			for (const NetProtocol::RosterEntry& entry: config.Roster) {
				if (entry.Slot >= NetProtocol::c_MaxPlayers) {
					continue;
				}
				NetRosterEntry& out = Roster[entry.Slot];
				out.Slot = entry.Slot;
				out.Active = entry.Active;
				out.Human = entry.Human;
				out.Remote = entry.Remote;
				out.Team = entry.Team;
				out.ColorIndex = entry.ColorIndex;
				out.ControlMode = entry.Human ? static_cast<uint8_t>(NetProtocol::SlotControlMode::Human) : static_cast<uint8_t>(NetProtocol::SlotControlMode::AI);
				out.PlayerName = entry.PlayerName;
				if (entry.Human) {
					haveHuman = true;
				}
			}
			DesiredHumans = 0;
			for (const NetProtocol::RosterEntry& entry: config.Roster) {
				if (entry.Active && entry.Human) {
					++DesiredHumans;
				}
			}
			(void)haveHuman;
		}

		bool ParseInputLogFile(const std::string& path, NetProtocol::InputLogHeader& outHeader, std::string& outError) {
			outError.clear();
			std::ifstream file(path, std::ios::in | std::ios::binary);
			if (!file) {
				outError = "failed to open input log";
				return false;
			}
			file.seekg(0, std::ios::end);
			const std::streamoff size = file.tellg();
			if (size == 0) {
				outError = "empty input log";
				return false;
			}
			if (size < 0 || static_cast<uint64_t>(size) > NetProtocol::c_InputLogMaxFileBytes) {
				outError = "input log size invalid or exceeds bound";
				return false;
			}
			file.seekg(0, std::ios::beg);
			std::vector<uint8_t> data(static_cast<size_t>(size));
			if (!file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) {
				outError = "failed to read input log";
				return false;
			}
			size_t offset = 0;
			size_t consumed = 0;
			if (!NetProtocol::DecodeInputLogHeader(std::span<const uint8_t>(data.data(), data.size()), outHeader, consumed)) {
				outError = "invalid input log header";
				return false;
			}
			offset = consumed;
			ReplayBundles.clear();
			ReplayExpectedChecksums.clear();
			ReplaySlotOrders.clear();
			ReplayHasEndRecord = false;
			ReplayEndRecord = NetProtocol::InputLogEndRecord();
			ReplayHasBundle = false;
			ReplayLastBundleTick = 0;
			size_t recordCount = 0;
			while (offset < data.size()) {
				if (offset + NetProtocol::c_InputLogChunkHeaderBytes > data.size()) {
					outError = "truncated input log chunk header";
					return false;
				}
				bool compressed = false;
				uint32_t uncompressedSize = 0;
				uint32_t storedSize = 0;
				if (!NetProtocol::DecodeInputLogChunkHeader(std::span<const uint8_t>(data.data() + offset, data.size() - offset), compressed, uncompressedSize, storedSize)) {
					outError = "invalid input log chunk header";
					return false;
				}
				offset += NetProtocol::c_InputLogChunkHeaderBytes;
				if (storedSize > data.size() - offset) {
					outError = "truncated input log chunk payload";
					return false;
				}
				std::vector<uint8_t> chunk;
				if (compressed) {
					if (!NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(data.data() + offset, storedSize), uncompressedSize, chunk)) {
						outError = "invalid compressed input log chunk";
						return false;
					}
				} else {
					if (storedSize != uncompressedSize) {
						outError = "input log chunk size mismatch";
						return false;
					}
					chunk.assign(data.data() + offset, data.data() + offset + storedSize);
				}
				offset += storedSize;
				size_t pos = 0;
				while (pos < chunk.size()) {
					uint8_t recordType = 0;
					uint16_t payloadLength = 0;
					size_t headerBytes = 0;
					if (!NetProtocol::DecodeInputLogRecordHeader(std::span<const uint8_t>(chunk.data() + pos, chunk.size() - pos), recordType, payloadLength, headerBytes) || pos + headerBytes + payloadLength > chunk.size()) {
						outError = "invalid input log record";
						return false;
					}
					const std::span<const uint8_t> payloadSpan(chunk.data() + pos + headerBytes, payloadLength);
					pos += headerBytes + payloadLength;
					++recordCount;
					if (recordCount > NetProtocol::c_MaxInputLogRecords) {
						outError = "input log record count exceeds bound";
						return false;
					}
					switch (static_cast<NetProtocol::InputLogRecordType>(recordType)) {
						case NetProtocol::InputLogRecordType::OrderedBundle: {
							NetProtocol::InputBundle bundle;
							if (!NetProtocol::DecodeInputBundlePayload(payloadSpan, bundle)) {
								outError = "invalid ordered bundle record";
								return false;
							}
							ReplayBundles[bundle.Tick] = bundle;
							if (!ReplayHasBundle || bundle.Tick > ReplayLastBundleTick) {
								ReplayLastBundleTick = bundle.Tick;
								ReplayHasBundle = true;
							}
							break;
						}
						case NetProtocol::InputLogRecordType::SlotControlOrder: {
							NetProtocol::SlotControlOrderMessage order;
							if (!NetProtocol::DecodeSlotControlOrderPayload(payloadSpan, order)) {
								outError = "invalid slot control order record";
								return false;
							}
							ClientPendingOrder pending;
							pending.IsSlotControl = true;
							pending.Sequence = order.OrderSequence;
							pending.EffectiveTick = order.EffectiveTick;
							pending.Slot = order.Slot;
							pending.Mode = order.Mode;
							ReplaySlotOrders.push_back(pending);
							break;
						}
						case NetProtocol::InputLogRecordType::MatchControlOrder: {
							NetProtocol::MatchControlOrderMessage order;
							if (!NetProtocol::DecodeMatchControlOrderPayload(payloadSpan, order)) {
								outError = "invalid match control order record";
								return false;
							}
							break;
						}
						case NetProtocol::InputLogRecordType::Checksum: {
							NetProtocol::InputLogChecksumRecord checksum;
							if (!NetProtocol::DecodeInputLogChecksumRecord(payloadSpan, checksum)) {
								outError = "invalid checksum record";
								return false;
							}
							ReplayExpectedChecksums[checksum.Tick] = checksum.Hash;
							break;
						}
						case NetProtocol::InputLogRecordType::End: {
							NetProtocol::InputLogEndRecord endRecord;
							if (!NetProtocol::DecodeInputLogEndRecord(payloadSpan, endRecord)) {
								outError = "invalid end record";
								return false;
							}
							ReplayHasEndRecord = true;
							ReplayEndRecord = endRecord;
							break;
						}
						default:
							outError = "unknown input log record type";
							return false;
					}
				}
			}
			if (!ReplayHasEndRecord) {
				outError = "input log missing end record";
				return false;
			}
			// EndRecord.FinalTick is authoritative: truncate any pipelined bundles recorded at/after it so replay
			// runs exactly FinalTick ticks (recording may have stopped without an End order, e.g. -sim-updates N).
			const uint32_t finalTick = ReplayEndRecord.FinalTick;
			for (auto it = ReplayBundles.lower_bound(finalTick); it != ReplayBundles.end();) {
				it = ReplayBundles.erase(it);
			}
			ReplayHasBundle = !ReplayBundles.empty();
			ReplayLastBundleTick = ReplayHasBundle ? ReplayBundles.rbegin()->first : 0;
			std::stable_sort(ReplaySlotOrders.begin(), ReplaySlotOrders.end(), [](const ClientPendingOrder& left, const ClientPendingOrder& right) { return left.EffectiveTick < right.EffectiveTick; });
			return true;
		}

		void FailReplay(const std::string& detail) {
			if (!ReplayMismatch) {
				ReplayMismatch = true;
				ReplayError = detail;
				FatalError = true;
				ErrorDetail = detail;
				RTE::NetLog::Instance().LogFields(NextSimTick, "replay_mismatch", {{"detail", detail}});
			}
			ReplayFinished = true;
			MatchRunning = false;
			MatchEnded = true;
			TickInProgress = false;
			Waiting = false;
			WaitingSlotMask = 0;
		}

		void FinishReplayTick() {
			if (!ReplayActive || ReplayFinished) {
				return;
			}
			// EndRecord.FinalTick is authoritative: replay stops exactly at FinalTick (recorded bundles at or
			// after FinalTick were truncated by ParseInputLogFile).
			const uint32_t finalTick = ReplayEndRecord.FinalTick;
			if (NextSimTick < finalTick) {
				return;
			}
			if (NextSimTick > finalTick) {
				FailReplay("replay exceeded recorded final tick: expected=" + std::to_string(finalTick) + " actual=" + std::to_string(NextSimTick));
				return;
			}
			const uint64_t finalHash = DeterminismChecker::ComputeSimStateHash(true);
			ReplayFinalHashChecked = finalHash;
			const bool hashMatches = ReplayHasEndRecord && ReplayEndRecord.FinalHash == finalHash && ReplayEndRecord.FinalTick == NextSimTick;
			ReplayFinalHashMatched = hashMatches;
			ReplayFinished = true;
			MatchRunning = false;
			MatchEnded = true;
			TickInProgress = false;
			if (!hashMatches) {
				FailReplay("replay final hash mismatch: expected tick=" + std::to_string(ReplayEndRecord.FinalTick) + " hash=" + std::to_string(ReplayEndRecord.FinalHash) + " actual tick=" + std::to_string(NextSimTick) + " hash=" + std::to_string(finalHash));
				return;
			}
			RTE::NetLog::Instance().LogFields(NextSimTick, "replay_end", {{"tick", std::to_string(NextSimTick)}, {"hash", std::to_string(finalHash)}});
		}

		bool StartReplayInternal(const std::string& path, std::string& outError) {
			if (Started || Configured) {
				StopLobbyAndReset();
			}
			NetProtocol::InputLogHeader header;
			// Reset first (clears replay maps), then parse the log into those maps.
			NetLaunchConfig replayConfig = NetLaunchConfig();
			replayConfig.Enabled = true;
			replayConfig.Mode = static_cast<uint8_t>(Mode::Replay);
			Config = replayConfig;
			SessionMode = Mode::Replay;
			Configured = true;
			Started = true;
			ShuttingDown = false;
			ResetForStart();
			if (!ParseInputLogFile(path, header, outError)) {
				Configured = false;
				Started = false;
				SessionMode = Mode::Offline;
				return false;
			}
			Config.Enabled = true;
			Config.Mode = static_cast<uint8_t>(Mode::Replay);
			Config.Port = NetProtocol::c_DefaultPort;
			Config.Slots = header.StartConfig.TotalSlots;
			Config.Humans = 2;
			Config.PlayerName = "Replay";
			Config.ActivityType = header.StartConfig.ActivityType;
			Config.ActivityName = header.StartConfig.ActivityName;
			Config.ScenarioName = header.StartConfig.ScenarioName;
			Config.LobbyMode = false;
			Config.DedicatedHost = false;
			Config.InputLogPath.clear();
			ApplyStartConfigToRoster(header.StartConfig);
			LocalSlot = 0;
			HasStartConfig = true;
			if (!SimConfig::FreezeForMatch(header.StartConfig.MatchSimConfig)) {
				outError = "failed to freeze replay SimConfig";
				Configured = false;
				Started = false;
				SessionMode = Mode::Offline;
				return false;
			}
			ReplayActive = true;
			ReplayMismatch = false;
			ReplayFinished = false;
			ReplayError.clear();
			StartMatchCommon(false, 0, header.StartConfig.DelayTicks, HumanMask);
			SessionMode = Mode::Replay;
			ApplyReplaySlotOrdersDue();
			RTE::NetLog::Instance().LogFields(0, "replay_start", {{"slots", std::to_string(TotalSlots)}, {"delay", std::to_string(static_cast<int>(DelayTicks))}, {"bundles", std::to_string(ReplayBundles.size())}});
			return true;
		}

		void StartHost() {
			if (Config.AllowModSync && (Config.RequireEncryption || !Config.Password.empty())) {
				// H2 fail-closed (defense in depth): secure hosts cannot negotiate plaintext mod sync.
				SetFatal("mod sync cannot be combined with encryption or a password (secure mode)");
				return;
			}
			EnsureLocalManifest(false, true);
			if (!LocalManifestReady || LocalManifestFailed) {
				SetFatal("local mod manifest failed: " + (LocalManifestError.empty() ? std::string("manifest computation failed") : LocalManifestError));
				return;
			}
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
			NetMessage("host started on port " + std::to_string(Config.Port));
			std::string mapperStatus = "disabled";
			if (g_SettingsMan.GetEnableUPnP()) {
				if (!PortMapper) {
					PortMapper = std::make_unique<NetPortMapper>();
				}
				NetPortMapper::Config mapperConfig;
				mapperConfig.InternalPort = HostUdpPort;
				mapperConfig.ExternalPort = HostUdpPort;
				mapperConfig.TimeoutMs = 800; // Total bounded budget so hosting start never blocks for seconds.
				mapperConfig.EnableNatPmp = true;
				mapperConfig.EnableUpnp = true;
				const NetPortMapper::Result mapResult = PortMapper->Start(mapperConfig);
				PortMapperMapped = mapResult.Mapped;
				mapperStatus = mapResult.Mapped ? mapResult.Method : (mapResult.Attempted ? "failed" : "disabled");
				RTE::NetLog::Instance().LogFields(0, "port_mapper", {{"enabled", "1"}, {"attempted", mapResult.Attempted ? "1" : "0"}, {"mapped", mapResult.Mapped ? "1" : "0"}, {"method", mapResult.Method}, {"detail", mapResult.Detail}, {"tcp_port", std::to_string(HostTcpPort)}, {"udp_port", std::to_string(HostUdpPort)}});
				if (!mapResult.Mapped) {
					NetMessage("UPnP/NAT-PMP mapping failed (" + mapResult.Detail + "); forward TCP+UDP " + std::to_string(HostTcpPort) + " manually on your router");
				}
			} else {
				RTE::NetLog::Instance().LogFields(0, "port_mapper", {{"enabled", "0"}, {"attempted", "0"}, {"mapped", "0"}, {"method", "disabled"}, {"detail", "setting_off"}});
			}
			RTE::NetLog::Instance().LogFields(0, "host_start", {{"port", std::to_string(Config.Port)}, {"mode", Config.DedicatedHost ? "dedicated" : "direct"}, {"lobby", Config.LobbyMode ? "1" : "0"}, {"slots", std::to_string(Config.Slots)}, {"humans", std::to_string(Config.Humans)}, {"mapper", mapperStatus}, {"encryption_required", Config.RequireEncryption ? "1" : "0"}, {"login", Config.Password.empty() ? "none" : "required"}});
			LogState("host", "WaitingForConfig");
		}

		void StartClient() {
			EnsureLocalManifest(false, true);
			if (!LocalManifestReady || LocalManifestFailed) {
				SetFatal("local mod manifest failed: " + (LocalManifestError.empty() ? std::string("manifest computation failed") : LocalManifestError));
				return;
			}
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
			NetMessage("client started for " + Config.JoinHostPort + ":" + std::to_string(Config.Port));
			RTE::NetLog::Instance().LogFields(0, "client_start", {{"port", std::to_string(Config.Port)}, {"lobby", Config.LobbyMode ? "1" : "0"}});
			LogState("client", "Connecting");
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

		bool HostRttSamplesReady() const {
			for (const HostPeer& peer: Clients) {
				if (IsPeerStartParticipant(peer) && (!peer.Conn || !peer.Conn->HasRttSample())) {
					return false;
				}
			}
			return true;
		}

		/// Bounded wait for at least one RTT/jitter sample from every start participant before computing D.
		/// Returns true when ready or when the bounded window expires (documented fallback: no sample -> LAN D=2).
		bool HostWaitForRttSamples(uint64_t nowUs) {
			if (HostRttSamplesReady()) {
				HostRttWaitStartUs = 0;
				return true;
			}
			if (HostRttWaitStartUs == 0) {
				HostRttWaitStartUs = nowUs;
			}
			if (nowUs >= HostRttWaitStartUs && nowUs - HostRttWaitStartUs >= NetProtocol::c_HostRttSampleWaitMs * 1000ULL) {
				HostRttWaitStartUs = 0;
				RTE::NetLog::Instance().LogFields(NextSimTick, "rtt_sample_timeout", {{"waitedMs", std::to_string(NetProtocol::c_HostRttSampleWaitMs)}});
				return true;
			}
			return false;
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
			const std::string luaStateError = LocalLuaStateCountError(SimConfig::c_DeterministicLuaStateCount);
			if (!luaStateError.empty()) {
				FailLobbyStart(luaStateError);
				return false;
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
			EnsureLocalManifest(false);
			if (!LocalManifestReady || LocalManifestFailed) {
				FailLobbyStart("host manifest unavailable: " + (LocalManifestError.empty() ? std::string("manifest computation failed") : LocalManifestError));
				return false;
			}
			StartConfig.ModManifestDigest = LocalManifest.Digest;
			SimConfig config = SimConfig::IsAnyFrozen() ? SimConfig::GetActive() : SimConfig::CaptureFromCurrentSettings();
			// Network matches always run the deterministic threaded Lua state layout regardless of host-local settings.
			config.NumberOfLuaStatesOverride = SimConfig::c_DeterministicLuaStateCount;
			config.Normalize();
			if (!config.Validate()) {
				SetFatal("invalid host simulation config");
				return false;
			}
			if (g_LuaMan.IsInitialized() && g_LuaMan.GetInitializedSeedOffset() != config.SeedOffset) {
				FailLobbyStart("host seed " + std::to_string(config.SeedOffset) + " != local launch seed " + std::to_string(g_LuaMan.GetInitializedSeedOffset()) + "; launch all peers with the same -seed");
				return false;
			}
			StartConfig.MatchSimConfig = config;
			StartConfig.Seed = config.SeedOffset;

			uint32_t maxRtt = 0;
			uint32_t maxJitter = 0;
			bool anySample = false;
			for (const HostPeer& peer: Clients) {
				// Only established non-rejected start participants contribute RTT/jitter to D.
				if (IsPeerStartParticipant(peer) && peer.Conn && peer.Conn->HasRttSample()) {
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
				if (entry.Slot >= NetProtocol::c_MaxPlayers) {
					continue;
				}
				NetRosterEntry& out = Roster[entry.Slot];
				out.Slot = entry.Slot;
				out.Active = entry.Active;
				out.Human = entry.Human;
				out.Remote = entry.Remote;
				out.Team = entry.Team;
				out.ColorIndex = entry.ColorIndex;
				out.ControlMode = entry.Human ? static_cast<uint8_t>(NetProtocol::SlotControlMode::Human) : static_cast<uint8_t>(NetProtocol::SlotControlMode::AI);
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
			RTE::NetLog::Instance().LogFields(0, "start_config", {{"slots", std::to_string(StartConfig.TotalSlots)}, {"humans", std::to_string(static_cast<int>(DesiredHumans))}, {"delay", std::to_string(static_cast<int>(StartConfig.DelayTicks))}, {"seed", std::to_string(StartConfig.Seed)}, {"activity", StartConfig.ActivityType + "/" + StartConfig.ActivityName}, {"scenario", StartConfig.ScenarioName}});
			LogState("host", "ConfigAck");
			if (Config.LobbyMode) {
				LobbyStateMessage.Started = true;
				++LobbyStateMessage.Revision;
				BuildLobbyFlags();
				BroadcastLobbyRoster();
				LobbyUiState = LobbyState::Starting;
				LobbyFailure = LobbyFailureReason::None;
				LobbyErrorDetail.clear();
			}
			NetMessage("host sent StartConfig");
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
			LogState("host", "StartAck");
			NetMessage("host sent StartAck");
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
			LogState(hostSide ? "host" : "client", "Started");
			NetMessage(std::string(hostSide ? "host" : "client") + " StartMatchCommon startTick=" + std::to_string(startTick) + " delay=" + std::to_string(static_cast<int>(delay)) + " humanMask=" + std::to_string(activeHumanMask));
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
				if (!Config.InputLogPath.empty()) {
					if (!StartInputLogRecordingInternal(Config.InputLogPath)) {
						SetFatal("failed to start input log recording");
						return;
					}
				}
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
						NetMessage("host broadcast skip tick=" + std::to_string(bundle.Tick) + " slot=" + FormatSlot(peer.Slot) + " reason=" + reason);
					}
					continue;
				}
				std::vector<uint8_t> packet;
				if (!EncodeInputPacketForConnection(*peer.Conn, bundle, payload, peer.Conn->GetSessionToken(), packet)) {
					if (!peer.LoggedBroadcastEncodeFail) {
						peer.LoggedBroadcastEncodeFail = true;
						NetMessage("host broadcast encodeFail tick=" + std::to_string(bundle.Tick) + " slot=" + FormatSlot(peer.Slot) + " bytes=" + std::to_string(payload.size()));
					}
					continue;
				}
				MaxUdpPacketBytesSent = std::max(MaxUdpPacketBytesSent, static_cast<uint32_t>(packet.size()));
				MaxBundlePayloadBytesSent = std::max(MaxBundlePayloadBytesSent, static_cast<uint32_t>(payload.size()));
				size_t sent = 0;
				const NetSocket::IoStatus status = UdpSocket.SendTo(packet.data(), packet.size(), peer.UdpPeer, sent);
				const bool failed = status != NetSocket::IoStatus::Ok || sent != packet.size();
				const bool firstAttempt = !peer.LoggedBroadcastAttempt;
				peer.LoggedBroadcastAttempt = true;
				if (firstAttempt) {
					NetMessage("host broadcast tick=" + std::to_string(bundle.Tick) + " slot=" + FormatSlot(peer.Slot) + " bytes=" + std::to_string(packet.size()) + " status=" + IoStatusName(status) + " sent=" + std::to_string(sent));
				}
				if (failed) {
					const int statusCode = static_cast<int>(status);
					if (!peer.HasLoggedBroadcastFailure || peer.LastBroadcastFailureStatus != statusCode || peer.LastBroadcastFailureSent != sent) {
						if (!firstAttempt) {
							NetMessage("host broadcast failure tick=" + std::to_string(bundle.Tick) + " slot=" + FormatSlot(peer.Slot) + " status=" + IoStatusName(status) + " sent=" + std::to_string(sent));
						}
						peer.HasLoggedBroadcastFailure = true;
						peer.LastBroadcastFailureStatus = statusCode;
						peer.LastBroadcastFailureSent = sent;
					}
				} else {
					++BundlesSent;
					BytesSent += packet.size();
				}
			}
		}

		void TryBuildHostBundles() {
			if (!MatchRunning || DesyncPaused || FatalError || MatchEnded || Paused || SessionMode != Mode::Host || HumanMask == 0) {
				return;
			}
			for (;;) {
				if (IsHostTickBlockedByPendingOrder(NextHostBundleTick)) {
					return;
				}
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
					NetMessage("host built bundle tick=" + std::to_string(bundle.Tick) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)) + " frames=" + std::to_string(static_cast<unsigned>(NetProtocol::GetInputBundleFrameCount(bundle))));
				}
				const uint32_t builtTick = NextHostBundleTick;
				HostReadyBundles[builtTick] = bundle;
				RebroadcastBundles[builtTick] = bundle;
				RebroadcastCacheBytes += BundleCacheBytes(bundle);
				if (InputLogRecording) {
					std::vector<uint8_t> logPayload;
					if (NetProtocol::EncodeInputBundlePayload(bundle, logPayload)) {
						AppendInputLogRecord(NetProtocol::InputLogRecordType::OrderedBundle, logPayload);
					}
				}
				BroadcastBundle(bundle);
				PendingByTick.erase(it);
				++NextHostBundleTick;
				++InputLogTicks;
				// Bound the NACK/resend cache to 120 ticks and 100 KiB (never re-adds consumed ticks to HostReadyBundles).
				while (!RebroadcastBundles.empty()) {
					const bool tooOld = static_cast<uint64_t>(RebroadcastBundles.begin()->first) + NetProtocol::c_MaxBundleCacheTicks < static_cast<uint64_t>(NextHostBundleTick);
					const bool tooBig = RebroadcastCacheBytes > NetProtocol::c_MaxBundleCacheBytes && RebroadcastBundles.size() > 1;
					if (!tooOld && !tooBig) {
						break;
					}
					const size_t removedBytes = BundleCacheBytes(RebroadcastBundles.begin()->second);
					RebroadcastCacheBytes = removedBytes <= RebroadcastCacheBytes ? RebroadcastCacheBytes - removedBytes : 0;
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

		/// Bounded post-End convergence: keep servicing the last cached bundles after the host applied an
		/// End order so lagging clients can advance to the End tick instead of failing on a missing bundle.
		void ServicePostEndHost(uint64_t nowUs) {
			if (!MatchEnded || FatalError || DesyncPaused || SessionMode != Mode::Host) {
				return;
			}
			if (nowUs < LastRebroadcastUs || nowUs - LastRebroadcastUs < c_PostEndRebroadcastIntervalUs) {
				return;
			}
			bool anyEstablishedPeer = false;
			for (HostPeer& peer: Clients) {
				if (peer.Conn && peer.Conn->IsEstablished() && peer.UdpPeer.IsValid()) {
					anyEstablishedPeer = true;
					break;
				}
			}
			if (!anyEstablishedPeer || RebroadcastBundles.empty()) {
				return;
			}
			LastRebroadcastUs = nowUs;
			size_t skip = RebroadcastBundles.size() > c_PostEndRebroadcastWindow ? RebroadcastBundles.size() - c_PostEndRebroadcastWindow : 0;
			auto it = RebroadcastBundles.begin();
			std::advance(it, static_cast<std::ptrdiff_t>(skip));
			for (; it != RebroadcastBundles.end(); ++it) {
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
			if (!MatchRunning || DesyncPaused || MatchEnded || Paused || TickInProgress || SessionMode != Mode::Host) {
				Waiting = false;
				WaitingSlotMask = 0;
				return;
			}
			ApplyHostPendingOrders(nowUs);
			if (Paused || MatchEnded || !MatchRunning) {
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
				if (!StallDeadlineExceeded) {
					RTE::NetLog::Instance().LogFields(NextSimTick, "stall", {{"mask", std::to_string(static_cast<unsigned>(missing))}, {"elapsedMs", std::to_string((nowUs - WaitStartUs) / 1000ULL)}});
				}
				StallDeadlineExceeded = true;
			}
			// Deterministic grace timeout: convert missing remote human slots to AI via reliable SlotControlOrder.
			if (nowUs >= WaitStartUs && nowUs - WaitStartUs > NetProtocol::c_GraceTimeoutMs * 1000ULL && missing != 0) {
				const uint16_t candidateMask = static_cast<uint16_t>(missing & static_cast<uint16_t>(~(1U << LocalSlot)) & ~HostGracePendingMask);
				for (uint8_t slot = 1; slot < NetProtocol::c_MaxPlayers; ++slot) {
					const uint16_t bit = static_cast<uint16_t>(1U << slot);
					if ((candidateMask & bit) == 0 || (HumanMask & bit) == 0) {
						continue;
					}
					bool pendingSameSlot = false;
					for (const PendingOrder& pending: HostPendingOrders) {
						if (pending.IsSlotControl && pending.Slot == slot) {
							pendingSameSlot = true;
							break;
						}
					}
					if (pendingSameSlot) {
						continue;
					}
					if (HostIssueSlotControlOrder(slot, static_cast<uint8_t>(NetProtocol::SlotControlMode::AI), static_cast<uint8_t>(NetProtocol::SlotControlReason::GraceTimeout), NextHostBundleTick)) {
						HostGracePendingMask |= bit;
						RTE::NetLog::Instance().LogFields(NextHostBundleTick, "grace_timeout", {{"slot", std::to_string(slot)}, {"tick", std::to_string(NextHostBundleTick)}});
					}
					break; // One takeover order per grace expiry; later slots follow on subsequent polls.
				}
			}
		}

		void UpdateClientWaiting(uint64_t nowUs) {
			if (!MatchRunning || DesyncPaused || MatchEnded || Paused || TickInProgress || SessionMode != Mode::Client) {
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
			// Rate-limited NACK for missing ordered bundles (host retransmits cached bundles over UDP).
			if (nowUs >= WaitStartUs && nowUs - WaitStartUs >= 150000ULL && (LastClientNackUs == 0 || nowUs < LastClientNackUs || nowUs - LastClientNackUs >= 200000ULL)) {
				SendClientBundleNack(nowUs);
			}
		}

		void SendClientFrameToHost(uint32_t tick, const PlayerInputFrame& frame, uint64_t nowUs) {
			if (SessionMode != Mode::Client || !ClientConnection || !ClientConnection->IsEstablished() || !UdpBound || !HostUdpAddressValid) {
				return;
			}
			if (LocalSlot >= NetProtocol::c_MaxPlayers || (HumanMask & static_cast<uint16_t>(1U << LocalSlot)) == 0) {
				return; // The local slot was taken over by a deterministic SlotControlOrder; stop contributing frames.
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
			if (!EncodeInputPacketForConnection(*ClientConnection, bundle, payload, ClientConnection->GetSessionToken(), packet)) {
				return;
			}
			size_t sent = 0;
			const NetSocket::IoStatus sendStatus = UdpSocket.SendTo(packet.data(), packet.size(), HostUdpAddress, sent);
			if (sendStatus == NetSocket::IoStatus::Ok && sent == packet.size()) {
				BytesSent += packet.size();
			}
			SentClientFrame stored;
			stored.Frame = frame;
			stored.LastSentUs = nowUs;
			SentFrames[tick] = stored;
		}

		void ResendClientFrames(uint64_t nowUs) {
			if (SessionMode != Mode::Client || !MatchRunning || DesyncPaused) {
				return;
			}
			if (LocalSlot >= NetProtocol::c_MaxPlayers || (HumanMask & static_cast<uint16_t>(1U << LocalSlot)) == 0) {
				SentFrames.clear();
				return; // The local slot was taken over by a deterministic SlotControlOrder; never resend stale frames.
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
						if (EncodeInputPacketForConnection(*ClientConnection, bundle, payload, ClientConnection->GetSessionToken(), packet)) {
							size_t sent = 0;
							const NetSocket::IoStatus resendStatus = UdpSocket.SendTo(packet.data(), packet.size(), HostUdpAddress, sent);
							if (resendStatus == NetSocket::IoStatus::Ok && sent == packet.size()) {
								BytesSent += packet.size();
							}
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
			if (NetProtocol::IsModSyncControlMessageType(type)) {
				if (!peer.ModSyncPending) {
					// Stray mod-sync frame outside a pending sync: ignore and account, never remove an
					// established/lobby peer for a stray control frame (N3).
					++RateLimitedMessages;
					if (!peer.LoggedRateLimit) {
						peer.LoggedRateLimit = true;
						RTE::NetLog::Instance().LogFields(NextSimTick, "mod_sync_stray", {{"slot", std::to_string(peer.Slot)}, {"type", std::to_string(type)}});
					}
					return;
				}
				const auto messageType = static_cast<NetProtocol::MessageType>(type);
				const bool isControlFrame = messageType == NetProtocol::MessageType::ModManifestRequest || messageType == NetProtocol::MessageType::ModManifestResponse || messageType == NetProtocol::MessageType::ModSyncAccept || messageType == NetProtocol::MessageType::ModSyncDecline || messageType == NetProtocol::MessageType::ModSyncError || messageType == NetProtocol::MessageType::ModSyncComplete || messageType == NetProtocol::MessageType::ModSyncOverwriteConsent;
				if (isControlFrame && !peer.ModSyncControlLimiter.Consume(NowUs(), 1)) {
					++RateLimitedMessages;
					RTE::NetLog::Instance().LogFields(0, "rate_limit", {{"slot", std::to_string(peer.Slot)}, {"kind", "mod_sync_control"}});
					return;
				}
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
						NetMessage("host peer slot " + FormatSlot(peer.Slot) + " udpPeer " + FormatAddress(peer.UdpPeer) + " tcpIp " + FormatIPv4(peer.TcpPeer.IPv4NetworkOrder));
					}
					peer.Ready = true;
					NetMessage("host received StartReady slot " + FormatSlot(peer.Slot));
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
				case NetProtocol::MessageType::BundleNack: {
					HandleHostBundleNack(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::OrderAck: {
					HandleHostOrderAck(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::MatchControlRequest: {
					NetProtocol::MatchControlRequestMessage request;
					if (!NetProtocol::DecodeMatchControlRequestPayload(bytes, request) || request.Slot != peer.Slot) {
						RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "invalid MatchControlRequest");
						return;
					}
					const uint64_t nowUs = NowUs();
					if (!peer.OrderRequestLimiter.Consume(nowUs, 1)) {
						++RateLimitedMessages;
						if (!peer.LoggedRateLimit) {
							peer.LoggedRateLimit = true;
							RTE::NetLog::Instance().LogFields(NextSimTick, "rate_limit", {{"slot", std::to_string(peer.Slot)}, {"kind", "match_request"}});
						}
						return;
					}
					if (request.ClientSequence == peer.LastOrderRequestSequence) {
						return; // Idempotent duplicate request.
					}
					peer.LastOrderRequestSequence = request.ClientSequence;
					if (!MatchRunning || (Paused && request.Action == static_cast<uint8_t>(NetProtocol::MatchControlAction::Pause))) {
						return;
					}
					HostIssueMatchControlOrder(request.Action, peer.Slot);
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
						++RateLimitedMessages;
						RTE::NetLog::Instance().LogFields(NextSimTick, "rate_limit", {{"slot", std::to_string(peer.Slot)}, {"kind", "lobby_update"}});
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
					if ((update.RequestedFlags & NetProtocol::c_LobbyUpdateSpectator) != 0 && update.Spectator != 0) {
						// Phase 10 restart-only fallback: spectators are disabled; refuse with a visible typed error.
						SendLobbyErrorToPeer(peer, NetProtocol::LobbyErrorReason::InvalidRequest, MultiplayerMan::SpectatorPolicyReasonText());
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
				case NetProtocol::MessageType::ModManifestRequest: {
					HostHandleManifestRequest(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::ModManifestResponse: {
					HostHandleClientManifestResponse(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::ModSyncAccept: {
					HostHandleClientAccept(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::ModSyncDecline: {
					HostHandleDecline(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::ModSyncChunkRequest: {
					HostHandleChunkRequest(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::ModSyncFileComplete: {
					HostHandleFileComplete(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::ModSyncComplete: {
					HostHandleSyncComplete(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::ModSyncError: {
					HostHandleSyncError(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::ModSyncOverwriteConsent: {
					HostHandleOverwriteConsent(peer, payload, NowUs());
					return;
				}
				case NetProtocol::MessageType::LobbyRoster:
				case NetProtocol::MessageType::LobbyError:
				case NetProtocol::MessageType::ChatMessage:
				case NetProtocol::MessageType::StartConfig:
				case NetProtocol::MessageType::StartAck:
				case NetProtocol::MessageType::DesyncPause:
				case NetProtocol::MessageType::TickWait:
				case NetProtocol::MessageType::SlotControlOrder:
				case NetProtocol::MessageType::MatchControlOrder:
				case NetProtocol::MessageType::ModSyncOffer:
				case NetProtocol::MessageType::ModSyncModuleFiles:
				case NetProtocol::MessageType::ModSyncChunk:
				case NetProtocol::MessageType::ModSyncResult:
				case NetProtocol::MessageType::ModSyncProgress:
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
			RTE::NetLog::Instance().LogFields(checksumTick, "checksum_mismatch", {{"slot", std::to_string(slot)}, {"hostHash", std::to_string(hostHash)}, {"peerHash", std::to_string(peerHash)}});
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

		void HandleClientControlMessage(uint16_t type, const std::vector<uint8_t>& payload, uint64_t nowUs) {
			if (NetProtocol::IsModSyncControlMessageType(type)) {
				if (ClientConnection && ClientConnection->IsEstablished() && SyncState == ModSyncState::Idle) {
					RTE::NetLog::Instance().LogFields(0, "mod_sync_stray", {{"side", "client"}, {"type", std::to_string(type)}});
					return; // Stray post-handshake frame: ignore safely (N3).
				}
				const auto messageType = static_cast<NetProtocol::MessageType>(type);
				const bool isControlFrame = messageType == NetProtocol::MessageType::ModManifestRequest || messageType == NetProtocol::MessageType::ModManifestResponse || messageType == NetProtocol::MessageType::ModSyncOffer || messageType == NetProtocol::MessageType::ModSyncError || messageType == NetProtocol::MessageType::ModSyncResult;
				if (isControlFrame && !SyncControlLimiter.Consume(nowUs, 1)) {
					++RateLimitedMessages;
					RTE::NetLog::Instance().LogFields(0, "rate_limit", {{"side", "client"}, {"kind", "mod_sync_control"}});
					return;
				}
			}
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
					const std::string luaStateError = LocalLuaStateCountError(config.MatchSimConfig.NumberOfLuaStatesOverride);
					if (!luaStateError.empty()) {
						SetFatal(luaStateError);
						return;
					}
					if (SimConfig::IsLaunchPrepared() && SimConfig::GetActive().SeedOffset != config.Seed) {
						const uint32_t localSeed = SimConfig::GetActive().SeedOffset;
						SetFatal("host seed " + std::to_string(config.Seed) + " != local launch seed " + std::to_string(localSeed) + "; launch all peers with the same -seed");
						return;
					}
					if (g_LuaMan.IsInitialized() && g_LuaMan.GetInitializedSeedOffset() != config.Seed) {
						const uint32_t localSeed = g_LuaMan.GetInitializedSeedOffset();
						SetFatal("host seed " + std::to_string(config.Seed) + " != local launch seed " + std::to_string(localSeed) + "; launch all peers with the same -seed");
						return;
					}
					StartConfig = config;
					HasStartConfig = true;
					NetMessage("client received StartConfig");
					TotalSlots = config.TotalSlots;
					DelayTicks = config.DelayTicks;
					HumanMask = NetProtocol::GetHumanSlotMask(config.Roster);
					for (uint8_t slot = 0; slot < NetProtocol::c_MaxPlayers; ++slot) {
						Roster[slot] = NetRosterEntry();
					}
					for (const NetProtocol::RosterEntry& entry: config.Roster) {
						if (entry.Slot >= NetProtocol::c_MaxPlayers) {
							continue;
						}
						NetRosterEntry& out = Roster[entry.Slot];
						out.Slot = entry.Slot;
						out.Active = entry.Active;
						out.Human = entry.Human;
						out.Remote = entry.Remote;
						out.Team = entry.Team;
						out.ColorIndex = entry.ColorIndex;
						out.ControlMode = entry.Human ? static_cast<uint8_t>(NetProtocol::SlotControlMode::Human) : static_cast<uint8_t>(NetProtocol::SlotControlMode::AI);
						out.PlayerName = entry.PlayerName;
					}
					RTE::NetLog::Instance().LogFields(0, "start_config", {{"slots", std::to_string(config.TotalSlots)}, {"delay", std::to_string(static_cast<int>(config.DelayTicks))}, {"seed", std::to_string(config.Seed)}, {"activity", config.ActivityType + "/" + config.ActivityName}, {"scenario", config.ScenarioName}});
					LogState("client", "ConfigAck");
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
					NetMessage("client sent StartReady");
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
					NetMessage("client received StartAck");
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
				case NetProtocol::MessageType::SlotControlOrder: {
					NetProtocol::SlotControlOrderMessage order;
					if (!NetProtocol::DecodeSlotControlOrderPayload(bytes, order)) {
						SetFatal("invalid SlotControlOrder from host");
						return;
					}
					if (!NetProtocol::IsOrderEffectiveTickInWindow(order.EffectiveTick, NextSimTick)) {
						// Explicit late/out-of-window policy: ignore without acking so the host barrier times out
						// and drops this peer instead of applying a roster change it cannot mirror.
						RTE::NetLog::Instance().LogFields(order.EffectiveTick, "order_rejected", {{"kind", "slot"}, {"seq", std::to_string(order.OrderSequence)}, {"reason", order.EffectiveTick < NextSimTick ? "late" : "window"}});
						return;
					}
					NetProtocol::OrderAckMessage ack;
					ack.OrderSequence = order.OrderSequence;
					ack.Kind = static_cast<uint8_t>(NetProtocol::OrderKind::SlotControl);
					ack.Slot = LocalSlot;
					ack.Reserved = 0;
					if (SeenHostOrders.find(order.OrderSequence) != SeenHostOrders.end()) {
						if (SessionMode == Mode::Client) {
							SendOrderAckToHost(ack);
						}
						return;
					}
					if (ClientPendingOrders.size() >= NetProtocol::c_MaxPendingOrders) {
						RTE::NetLog::Instance().LogFields(order.EffectiveTick, "order_rejected", {{"kind", "slot"}, {"seq", std::to_string(order.OrderSequence)}, {"reason", "cap"}});
						return;
					}
					SeenHostOrders.insert(order.OrderSequence);
					while (SeenHostOrders.size() > NetProtocol::c_OrderHistoryCount) {
						SeenHostOrders.erase(SeenHostOrders.begin());
					}
					if (SessionMode == Mode::Client) {
						SendOrderAckToHost(ack);
					}
					ClientPendingOrder pending;
					pending.IsSlotControl = true;
					pending.Sequence = order.OrderSequence;
					pending.EffectiveTick = order.EffectiveTick;
					pending.Slot = order.Slot;
					pending.Mode = order.Mode;
					ClientPendingOrders.push_back(pending);
					RTE::NetLog::Instance().LogFields(order.EffectiveTick, "order_received", {{"kind", "slot"}, {"slot", std::to_string(order.Slot)}, {"seq", std::to_string(order.OrderSequence)}});
					return;
				}
				case NetProtocol::MessageType::MatchControlOrder: {
					NetProtocol::MatchControlOrderMessage order;
					if (!NetProtocol::DecodeMatchControlOrderPayload(bytes, order)) {
						SetFatal("invalid MatchControlOrder from host");
						return;
					}
					if (!NetProtocol::IsOrderEffectiveTickInWindow(order.EffectiveTick, NextSimTick)) {
						RTE::NetLog::Instance().LogFields(order.EffectiveTick, "order_rejected", {{"kind", "match"}, {"seq", std::to_string(order.OrderSequence)}, {"reason", order.EffectiveTick < NextSimTick ? "late" : "window"}});
						return;
					}
					NetProtocol::OrderAckMessage ack;
					ack.OrderSequence = order.OrderSequence;
					ack.Kind = static_cast<uint8_t>(NetProtocol::OrderKind::MatchControl);
					ack.Slot = LocalSlot;
					ack.Reserved = 0;
					if (SeenHostOrders.find(order.OrderSequence) != SeenHostOrders.end()) {
						if (SessionMode == Mode::Client) {
							SendOrderAckToHost(ack);
						}
						return;
					}
					if (ClientPendingOrders.size() >= NetProtocol::c_MaxPendingOrders) {
						RTE::NetLog::Instance().LogFields(order.EffectiveTick, "order_rejected", {{"kind", "match"}, {"seq", std::to_string(order.OrderSequence)}, {"reason", "cap"}});
						return;
					}
					SeenHostOrders.insert(order.OrderSequence);
					while (SeenHostOrders.size() > NetProtocol::c_OrderHistoryCount) {
						SeenHostOrders.erase(SeenHostOrders.begin());
					}
					if (SessionMode == Mode::Client) {
						SendOrderAckToHost(ack);
					}
					ClientPendingOrder pending;
					pending.IsSlotControl = false;
					pending.Sequence = order.OrderSequence;
					pending.EffectiveTick = order.EffectiveTick;
					pending.Slot = order.SourceSlot;
					pending.Mode = order.Action;
					ClientPendingOrders.push_back(pending);
					RTE::NetLog::Instance().LogFields(order.EffectiveTick, "order_received", {{"kind", "match"}, {"action", NetProtocol::MatchControlActionName(static_cast<NetProtocol::MatchControlAction>(order.Action))}, {"seq", std::to_string(order.OrderSequence)}});
					return;
				}
				case NetProtocol::MessageType::LobbyRoster: {
					if (!Config.LobbyMode) {
						// Dedicated lobby hosts send LobbyRoster to direct-IP clients too; ignore safely.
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
						// Ignore chat relayed by a dedicated lobby host to a direct-IP client.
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
				case NetProtocol::MessageType::ModManifestRequest: {
					HandleClientManifestRequest(payload, nowUs);
					return;
				}
				case NetProtocol::MessageType::ModManifestResponse: {
					HandleClientManifestResponse(payload, nowUs);
					return;
				}
				case NetProtocol::MessageType::ModSyncOffer: {
					HandleClientSyncOffer(payload, nowUs);
					return;
				}
				case NetProtocol::MessageType::ModSyncModuleFiles: {
					HandleClientSyncModuleFiles(payload, nowUs);
					return;
				}
				case NetProtocol::MessageType::ModSyncChunk: {
					HandleClientSyncChunk(payload, nowUs);
					return;
				}
				case NetProtocol::MessageType::ModSyncError: {
					HandleClientSyncError(payload, nowUs);
					return;
				}
				case NetProtocol::MessageType::ModSyncResult: {
					HandleClientSyncResult(payload, nowUs);
					return;
				}
				case NetProtocol::MessageType::ModSyncProgress: {
					HandleClientSyncProgress(payload, nowUs);
					return;
				}
				case NetProtocol::MessageType::ModSyncAccept:
				case NetProtocol::MessageType::ModSyncDecline:
				case NetProtocol::MessageType::ModSyncChunkRequest:
				case NetProtocol::MessageType::ModSyncFileComplete:
				case NetProtocol::MessageType::ModSyncComplete:
				case NetProtocol::MessageType::ModSyncOverwriteConsent:
				case NetProtocol::MessageType::LobbyClientUpdate:
				case NetProtocol::MessageType::ChatSend:
				case NetProtocol::MessageType::StartReady:
				case NetProtocol::MessageType::ChecksumReport:
				case NetProtocol::MessageType::DesyncReport:
				case NetProtocol::MessageType::BundleNack:
				case NetProtocol::MessageType::MatchControlRequest:
				case NetProtocol::MessageType::OrderAck:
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
				const bool eraseEarly = closed && (!it->Established || it->LobbyRejectedAdmission || (!Config.LobbyMode && !HostConfigSent && !MatchStarted) || MatchEnded);
				if (eraseEarly) {
					if (it->Conn && it->Conn->HasReject() && (Config.LobbyMode || it->LobbyRejectedAdmission)) {
						if (Config.LobbyMode) {
							++RejectedJoins;
						}
						// Phase 10: rejected late/mid-match joins (rejected-admission peers) also log the stable
						// visible reject reason/detail so tests and operators can audit fallback rejections.
						RTE::NetLog::Instance().LogFields(0, "handshake_reject", {{"side", "host"}, {"reason", NetProtocol::HandshakeRejectReasonName(it->Conn->GetRejectReason())}, {"detail", it->Conn->GetRejectDetail()}});
					}
					it = Clients.erase(it);
				} else {
					++it;
				}
			}
			// Accept new TCP connections while expected human peers remain (never accept during fatal/desync/after End).
			if (!FatalError && !DesyncPaused && !MatchEnded) {
				for (int acceptCount = 0; acceptCount < c_MaxHostAcceptsPerPoll; ++acceptCount) {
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
					EnsureLocalManifest(false);
					policy.ModManifestDigest = (LocalManifestReady && !LocalManifestFailed) ? LocalManifest.Digest : NetProtocol::ModManifestDigest{};
					policy.AllowModSync = HostModSyncEnabled;
					policy.RequireEncryption = Config.RequireEncryption;
					policy.Password = Config.Password;
					policy.PasswordRequired = !Config.Password.empty();
					policy.CurrentPlayerCount = static_cast<uint8_t>(1 + Clients.size());
					policy.MaxPlayers = DesiredHumans;
					if ((!LocalManifestReady || LocalManifestFailed || !LocalManifestError.empty()) && !policy.ForcedReject.has_value()) {
						// Fail closed: never admit against a broken local manifest computation.
						policy.ForcedReject = NetProtocol::HandshakeRejectReason::ProtocolError;
					}
					if (Config.LobbyMode) {
						uint8_t lobbyClientCount = 0;
						for (const HostPeer& existing: Clients) {
							if (!existing.LobbyRejectedAdmission) {
								++lobbyClientCount;
							}
						}
						policy.MaxPlayers = std::clamp<uint8_t>(LobbyStateMessage.MaxPlayers, 2, NetProtocol::c_MaxPlayers);
						policy.CurrentPlayerCount = static_cast<uint8_t>(1 + lobbyClientCount);
						policy.DeferActivitySelection = true;
						policy.PasswordRequired = !Config.Password.empty();
						policy.Password = Config.Password;
						policy.RequireEncryption = Config.RequireEncryption;
						if (HostConfigSent || MatchStarted) {
							// Typed late-join reject: accepted only to emit HandshakeReject(ShuttingDown); no slot
							// is assigned, peer never joins roster/participants, and the reject flush is best-effort.
							// Phase 10 restart-only fallback: tell the client rejoin is disabled and the host must restart.
							policy.ForcedReject = NetProtocol::HandshakeRejectReason::ShuttingDown;
							policy.ForcedRejectDetail = MultiplayerMan::RejoinPolicyReasonText();
							rejectAdmission = true;
						} else {
							const uint8_t totalSlots = std::clamp<uint8_t>(LobbyStateMessage.TotalSlots, 2, NetProtocol::c_MaxPlayers);
							for (uint8_t candidate = 1; candidate < totalSlots && candidate < NetProtocol::c_MaxPlayers; ++candidate) {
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
						if (HostConfigSent || MatchStarted) {
							// Phase 10 restart-only fallback: reject a late/mid-match join with a typed
							// HandshakeReject(ShuttingDown) carrying the visible rejoin-disabled reason. The peer is
							// accepted only to emit that reject: no slot is assigned, no roster/start state mutates
							// and the peer is dropped once the reject flush is attempted (best-effort FlushSend).
							policy.ForcedReject = NetProtocol::HandshakeRejectReason::ShuttingDown;
							policy.ForcedRejectDetail = MultiplayerMan::RejoinPolicyReasonText();
							rejectAdmission = true;
						} else {
							if (Clients.size() >= static_cast<size_t>(DesiredHumans - 1)) {
								NetCrypto::WipeString(policy.Password);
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
								NetCrypto::WipeString(policy.Password);
								accepted->Close();
								continue;
							}
						}
					}
					// N2: per-source-IP pending-handshake quota (all hosts, plaintext and secure) plus the
					// existing global pending secure cap. Established peers and already-admitted loopback
					// clients do not count as pending, so the 8-peer loopback smoke still fits. Over-quota
					// connections are closed without a slot assignment (no typed reject is sent because the
					// peer has not been admitted to a handshake yet); the accept path stays bounded.
					{
						const bool securePolicy = Config.RequireEncryption || !Config.Password.empty();
						std::vector<NetProtocol::PendingHandshakePeer> pendingPeers;
						pendingPeers.reserve(Clients.size());
						for (const HostPeer& existing: Clients) {
							NetProtocol::PendingHandshakePeer view;
							view.AddressNetworkOrder = existing.TcpPeer.IPv4NetworkOrder;
							view.Established = existing.Established;
							pendingPeers.push_back(view);
						}
						const uint32_t candidateAddress = peerAddress.IsValid() ? peerAddress.IPv4NetworkOrder : 0U;
						const size_t globalPendingQuota = securePolicy ? NetProtocol::c_MaxPendingSecureHandshakes : 0;
						const NetProtocol::PendingHandshakeQuota quota = NetProtocol::EvaluatePendingHandshakeQuota(pendingPeers, candidateAddress, NetProtocol::c_MaxPendingHandshakesPerIp, globalPendingQuota);
						if (!quota.Allowed) {
							NetCrypto::WipeString(policy.Password);
							if (ShouldLogHandshakeQuota(candidateAddress, nowUs)) {
								RTE::NetLog::Instance().LogFields(0, "handshake_quota", {{"reason", quota.PendingFromAddress >= NetProtocol::c_MaxPendingHandshakesPerIp ? "per_ip_pending" : "global_pending"}, {"pending", std::to_string(quota.PendingTotal)}});
							}
							accepted->Close();
							continue;
						}
					}
					uint32_t token = 0;
					uint64_t nonce = 0;
					if (!RandomNonZeroU32(token) || !RandomNonZeroU64(nonce)) {
						NetCrypto::WipeString(policy.Password);
						accepted->Close();
						continue;
					}
					peer.Slot = slot;
					peer.TcpPeer = peerAddress;
					peer.LobbyRejectedAdmission = rejectAdmission;
					peer.Conn = std::make_unique<NetConnection>();
					peer.Conn->SetHeartbeatIntervalMs(100);
					peer.Conn->SetHeartbeatTimeoutMs(15000);
					peer.Conn->AttachAcceptedSocket(std::move(accepted), peerAddress);
					peer.Conn->ConfigureHostHandshake(policy, slot, token, HostUdpPort, nonce);
					NetCrypto::WipeString(policy.Password);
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
					if (!peer.Established) {
						if (peer.Conn->HasReject() && peer.Conn->GetRejectReason() == NetProtocol::HandshakeRejectReason::ModMismatch && !peer.ModSyncMismatchRecorded) {
							peer.ModSyncMismatchRecorded = true;
							RecordModMismatchLine("slot " + FormatSlot(peer.Slot) + " manifest mismatch (client " + ShortHexText(DigestHex(peer.Conn->GetRemoteManifestDigest()), 12) + " host " + ShortHexText(LocalManifestHex, 12) + ")");
							RTE::NetLog::Instance().LogFields(0, "mod_mismatch", {{"slot", std::to_string(peer.Slot)}, {"detail", "handshake rejected"}});
						}
						if (peer.Conn->IsModSyncPending() && !peer.ModSyncPending && !peer.ModSyncMismatchRecorded) {
							HostInitPendingModSync(peer, nowUs);
						}
					}
					if (peer.Conn->IsEstablished()) {
						const bool justEstablished = !peer.Established;
						if (justEstablished) {
							if (peer.ModSyncPending) {
								ResetHostPeerSyncAll(peer);
							}
							NetMessage("host handshake established slot " + FormatSlot(peer.Slot));
							RTE::NetLog::Instance().LogFields(0, "handshake", {{"side", "host"}, {"slot", std::to_string(peer.Slot)}, {"peer", FormatAddress(peer.TcpPeer)}});
							const std::string hostAuth = peer.Conn->IsSecureControlActive() ? (peer.Conn->WasPasswordAuthenticated() ? "password" : "unauthenticated") : "none";
							RTE::NetLog::Instance().LogFields(0, "security", {{"side", "host"}, {"slot", std::to_string(peer.Slot)}, {"encrypted", peer.Conn->IsSecureControlActive() ? "1" : "0"}, {"login", peer.Conn->WasPasswordAuthenticated() ? "challenge" : "none"}, {"host_auth", hostAuth}, {"suite", std::to_string(peer.Conn->GetNegotiatedCryptoSuite())}});
							LogState("host", "Established");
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
								NetMessage("host rejecting late lobby join slot " + FormatSlot(peer.Slot) + " after start requested");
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
					if (peer.ModSyncPending && !peer.RemoveRequested && !peer.Established) {
						if (peer.ModSyncAccepted && !peer.ModSyncCompleteReceived) {
							HostTryStartModuleFiles(peer, nowUs); // Pumps one paced bounded file-list message per poll until all are sent.
						}
						if (!peer.RemoveRequested && peer.ModSyncOfferSent && peer.ModSyncPreviewNextModule < peer.ModSyncOfferModules.size()) {
							HostSendNextModulePreview(peer, nowUs); // Pre-consent bounded preview list (one module per poll, independent of Accept).
						}
						const bool awaitingConsentDecision = HostAwaitingConsentDecision(peer);
						const uint64_t modSyncTimeoutMs = awaitingConsentDecision ? NetProtocol::c_ModSyncConsentTimeoutMs : NetProtocol::c_ModSyncIdleTimeoutMs;
						if (!peer.RemoveRequested && peer.ModSyncLastActivityUs != 0 && nowUs > peer.ModSyncLastActivityUs && nowUs - peer.ModSyncLastActivityUs > modSyncTimeoutMs * 1000ULL) {
							AbortHostPeerModSync(peer, NetProtocol::ModSyncErrorCode::Timeout, awaitingConsentDecision ? "mod sync consent timeout" : "mod sync idle timeout", nowUs);
						}
					}
				}
				if (peer.RemoveRequested) {
					if (peer.Conn && peer.Conn->GetState() == NetConnection::State::Closing) {
						// B10: keep the connection in Closing until pending ModSyncResult/Disconnect bytes flush
						// (bounded by NetConnection's closing timeout); never drop queued result frames immediately.
						peer.Conn->UpdateAt(nowUs);
						if (peer.Conn->GetState() == NetConnection::State::Closing) {
							++index;
							continue;
						}
					}
					const bool wasEstablished = peer.Established;
					const uint8_t removedSlot = peer.Slot;
					const bool rejectedAdmission = peer.LobbyRejectedAdmission;
					if (peer.Conn) {
						peer.Conn->UpdateAt(nowUs);
						peer.Conn->Close();
					}
					NetMessage("host removed peer slot " + FormatSlot(removedSlot) + " after protocol violation/disconnect request");
					RTE::NetLog::Instance().LogFields(NextSimTick, "disconnect", {{"slot", std::to_string(removedSlot)}, {"reason", "protocol_or_request"}});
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
				if (closed && (!peer.Established || peer.LobbyRejectedAdmission || !MatchStarted || MatchEnded)) {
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
						NetMessage("host removed closed lobby peer slot " + FormatSlot(peer.Slot));
						RTE::NetLog::Instance().LogFields(NextSimTick, "disconnect", {{"slot", std::to_string(peer.Slot)}, {"reason", "closed"}});
						if (Config.LobbyMode) {
							OnLobbyPeerLeft(peer.Slot);
						}
					} else if (peer.Conn && peer.Conn->HasReject() && (Config.LobbyMode || peer.LobbyRejectedAdmission)) {
						if (Config.LobbyMode) {
							++RejectedJoins;
						}
						// Phase 10: audit rejected late/mid-match joins (rejected-admission peers) with reason/detail.
						RTE::NetLog::Instance().LogFields(0, "handshake_reject", {{"side", "host"}, {"reason", NetProtocol::HandshakeRejectReasonName(peer.Conn->GetRejectReason())}, {"detail", peer.Conn->GetRejectDetail()}});
					}
					Clients.erase(Clients.begin() + static_cast<std::ptrdiff_t>(index));
					continue;
				}
				++index;
			}

			if (FatalError || DesyncPaused) {
				return;
			}
			if (MatchEnded) {
				ServicePostEndHost(nowUs);
				return;
			}

			ApplyHostPendingOrders(nowUs);
			if (FatalError || DesyncPaused || MatchEnded) {
				return;
			}
			if (Config.DedicatedHost && Config.AutoStart && Config.LobbyMode && !HostConfigSent && !LobbyStateMessage.Started && !LobbyStartRequested) {
				int remoteHumans = 0;
				for (const NetProtocol::LobbyRosterEntry& entry: LobbyStateMessage.Roster) {
					if (entry.Active && entry.Human && entry.Remote && !entry.Spectator) {
						++remoteHumans;
					}
				}
				const int needed = std::max(1, static_cast<int>(LobbyStateMessage.MaxPlayers) - 1);
				if (remoteHumans >= needed) {
					LobbyStartRequested = true;
					RTE::NetLog::Instance().LogFields(0, "autostart", {{"remoteHumans", std::to_string(remoteHumans)}, {"needed", std::to_string(needed)}});
				}
			}

			if (!HostConfigSent) {
				if (Config.LobbyMode) {
					if (LobbyStartRequested) {
						if (!HostWaitForRttSamples(nowUs)) {
							return;
						}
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
					if (allReady) {
						if (!HostWaitForRttSamples(nowUs)) {
							return;
						}
						if (!BuildHostRosterAndConfig()) {
							return;
						}
						if (!SendStartConfigToPeers()) {
							return;
						}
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
			// Receive client single-slot UDP bundles and LAN discovery queries on the shared host UDP socket.
			uint8_t buffer[2048];
			for (int packetIndex = 0; packetIndex < c_MaxUdpPacketsPerPoll; ++packetIndex) {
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
				const bool inputType = packetDecoded && (header.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket) || header.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacketSecure));
				if (received > NetProtocol::c_MaxUdpPacketBytes || !inputType) {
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
						NetMessage("host peer slot " + FormatSlot(matchedPeer->Slot) + " udpPeer " + FormatAddress(matchedPeer->UdpPeer) + " fromSource");
					}
				}
				if (!matchedPeer->InputUdpLimiter.Consume(nowUs, 1)) {
					++BundlesRejected;
					++RateLimitedMessages;
					if (!matchedPeer->LoggedRateLimit) {
						matchedPeer->LoggedRateLimit = true;
						RTE::NetLog::Instance().LogFields(NextSimTick, "rate_limit", {{"slot", std::to_string(matchedPeer->Slot)}, {"kind", "input_udp"}});
					}
					continue;
				}
				BytesReceived += received;
				const bool peerSecure = matchedPeer->Conn->IsSecureControlActive();
				const uint8_t* bundlePtr = payloadPtr;
				size_t bundleSize = payloadSize;
				bool hasSecureTick = false;
				uint32_t secureTick = 0;
				if (peerSecure) {
					if (header.Type != static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacketSecure)) {
						++BundlesRejected;
						continue;
					}
					uint8_t direction = 0;
					uint8_t slot = 0;
					const uint8_t* mac = nullptr;
					const uint8_t* innerPayload = nullptr;
					size_t innerSize = 0;
					if (!NetProtocol::DecodeSecureInputPayload(std::span<const uint8_t>(payloadPtr, payloadSize), direction, slot, secureTick, mac, innerPayload, innerSize)) {
						++BundlesRejected;
						continue;
					}
					if (direction != matchedPeer->Conn->GetInboundUdpDirection() || slot != matchedPeer->Slot) {
						++BundlesRejected;
						continue;
					}
					if (matchedPeer->Conn->VerifyInboundUdp(secureTick, innerPayload, innerSize, mac) != NetConnection::UdpSecurityStatus::Ok) {
						++BundlesRejected;
						continue;
					}
					bundlePtr = innerPayload;
					bundleSize = innerSize;
					hasSecureTick = true;
				} else if (header.Type != static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket)) {
					++BundlesRejected;
					continue;
				}
				NetProtocol::InputBundle bundle;
				if (!NetProtocol::DecodeInputBundlePayload(std::span<const uint8_t>(bundlePtr, bundleSize), bundle)) {
					++BundlesRejected;
					continue;
				}
				if (hasSecureTick && bundle.Tick != secureTick) {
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
				ResetClientSync();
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
				EnsureLocalManifest(false);
				if (!LocalManifestReady || LocalManifestFailed) {
					LocalManifestError = LocalManifestError.empty() ? "manifest computation failed" : LocalManifestError;
					LobbyFailure = LobbyFailureReason::ProtocolError;
					SetFatal("local mod manifest failed: " + LocalManifestError);
					return;
				}
				request.ModManifestDigest = LocalManifest.Digest;
				if (!RandomNonZeroU64(request.ClientNonce)) {
					LobbyFailure = LobbyFailureReason::ProtocolError;
					SetFatal("secure random source failed");
					return;
				}
				connection->SetClientPassword(Config.Password);
				if (!connection->SendHandshakeCapabilities() || !connection->SendHandshakeRequest(request)) {
					connection->Close();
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
					NetMessage("client hostUdp " + FormatAddress(HostUdpAddress) + " localUdpPort=" + std::to_string(LocalUdpPort));
				}
				if (!HostUdpAddressValid) {
					SetFatal("host UDP endpoint is invalid");
					return;
				}
				AdvanceSessionTo(SessionState, NetProtocol::SessionState::WaitingForConfig);
				NetMessage("client handshake established slot " + FormatSlot(LocalSlot));
				RTE::NetLog::Instance().LogFields(0, "handshake", {{"side", "client"}, {"slot", std::to_string(LocalSlot)}});
				const std::string clientHostAuth = ClientConnection->IsSecureControlActive() ? (ClientConnection->WasPasswordAuthenticated() ? "password" : "unauthenticated") : "none";
				RTE::NetLog::Instance().LogFields(0, "security", {{"side", "client"}, {"slot", std::to_string(LocalSlot)}, {"encrypted", ClientConnection->IsSecureControlActive() ? "1" : "0"}, {"login", ClientConnection->WasPasswordAuthenticated() ? "challenge" : "none"}, {"host_auth", clientHostAuth}, {"suite", std::to_string(ClientConnection->GetNegotiatedCryptoSuite())}});
				ZeroPassword(); // Password no longer needed after the client handshake completed.
				LogState("client", "WaitingForConfig");
			}

			uint16_t messageType = 0;
			std::vector<uint8_t> payload;
			while (ClientConnection && ClientConnection->PopMessage(messageType, payload)) {
				if (!FatalError) {
					HandleClientControlMessage(messageType, payload, nowUs);
				}
			}

			if (IsClientModSyncTerminal()) {
				return; // Terminal mod-sync outcome already recorded; connection close is expected.
			}

			// Apply due tick-barrier orders before classifying a closed connection; a received End order is a
			// clean terminal (never HostLost) even if it arrived in the same read as Disconnect.
			ApplyClientOrdersDue();
			const NetConnection::State state = ClientConnection->GetState();
			if (IsClosedConnectionState(state)) {
				if (FatalError) {
					// A fatal/desync path initiated the close; keep its error/overlay classification.
					return;
				}
				if (IsClientModSyncActive()) {
					if (SyncState == ModSyncState::Installing && !SyncInstalledModules.empty()) {
						// B10: mods already installed/verified; a close while awaiting the result frame resolves
						// as RestartRequired (matching the 15 s result-timeout path) rather than generic Failed.
						SyncWaitingForResult = false;
						SyncState = ModSyncState::CompletedRestartRequired;
						SyncRestartRequired = true;
						SyncStatusText = "Mods installed; restart and rejoin (host result not received)";
						SyncLastActivityUs = nowUs;
						RTE::NetLog::Instance().LogFields(0, "mod_sync_result_lost", {{"detail", "connection closed while waiting for result"}});
						return;
					}
					FailClientModSync(NetProtocol::ModSyncErrorCode::InternalError, "connection closed during mod sync", nowUs, false);
					return;
				}
				if (ClientHasQueuedEndOrder()) {
					if (!MatchEnded) {
						ApplyClientQueuedEndNow();
					}
					if (!MatchEnded) {
						const uint32_t endTick = NextSimTick;
						MatchEnded = true;
						EndEffectiveTick = endTick;
						MatchRunning = false;
						TickInProgress = false;
						RTE::NetLog::Instance().LogFields(endTick, "match_end", {{"source", "host"}, {"reason", "closed_clean"}});
					}
					return;
				}
				if (ClientConnection->HasReject()) {
					const NetProtocol::HandshakeRejectReason rejectReason = ClientConnection->GetRejectReason();
					LobbyFailure = MapRejectReason(rejectReason);
					RTE::NetLog::Instance().LogFields(0, "handshake_reject", {{"side", "client"}, {"reason", NetProtocol::HandshakeRejectReasonName(rejectReason)}});
					if (rejectReason == NetProtocol::HandshakeRejectReason::ModMismatch) {
						RecordModMismatchLine("local " + ShortHexText(LocalManifestHex, 12) + "; " + ClientConnection->GetRejectDetail());
					}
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
			if (MatchEnded || !MatchRunning && MatchStarted) {
				return;
			}

			DriveClientModSync(nowUs);
			if (IsClientModSyncTerminal()) {
				return;
			}

			if (!HasStartConfig) {
				if (Config.LobbyMode) {
					if (LobbyStateMessage.Roster.empty() && nowUs > ConnectDeadlineUs && !IsClientModSyncActive()) {
						LobbyFailure = LobbyFailureReason::Timeout;
						SetFatal("lobby roster timeout");
					}
					return;
				}
				if (nowUs > ConnectDeadlineUs && !IsClientModSyncActive()) {
					LobbyFailure = LobbyFailureReason::Timeout;
					SetFatal("start timeout waiting for StartConfig");
				}
				return;
			}

			// Receive ordered bundles from host (may arrive before or after StartAck).
			uint8_t buffer[2048];
			for (int packetIndex = 0; packetIndex < c_MaxUdpPacketsPerPoll; ++packetIndex) {
				NetAddress source;
				size_t received = 0;
				const NetSocket::IoStatus status = UdpSocket.ReceiveFrom(buffer, sizeof(buffer), source, received);
				if (status == NetSocket::IoStatus::WouldBlock) {
					break;
				}
				if (status != NetSocket::IoStatus::Ok) {
					break;
				}
				BytesReceived += received;
				NetProtocol::UdpHeader header;
				const uint8_t* payloadPtr = nullptr;
				size_t payloadSize = 0;
				const bool tooLarge = received > NetProtocol::c_MaxUdpPacketBytes;
				const bool decoded = !tooLarge && NetProtocol::DecodeUdpPacket(std::span<const uint8_t>(buffer, received), header, payloadPtr, payloadSize);
				if (decoded && NetProtocol::IsDiscoveryUdpMessageType(header.Type)) {
					continue;
				}
				const bool typeOk = decoded && (header.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket) || header.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacketSecure));
				const bool tokenMatch = decoded && ClientConnection && header.SessionToken == ClientConnection->GetSessionToken();
				const bool sourceMatch = decoded && source == HostUdpAddress;
				if (!LoggedClientUdpRx) {
					LoggedClientUdpRx = true;
					NetMessage("client udp rx bytes=" + std::to_string(received) + " source=" + FormatAddress(source) + " expectedHost=" + FormatAddress(HostUdpAddress) + " tokenMatch=" + (tokenMatch ? "1" : "0") + " typeOk=" + (typeOk ? "1" : "0"));
				}
				if (tooLarge) {
					if (!LoggedClientRejectTooLarge) {
						LoggedClientRejectTooLarge = true;
						NetMessage("client reject tooLarge bytes=" + std::to_string(received) + " limit=" + std::to_string(NetProtocol::c_MaxUdpPacketBytes));
					}
					++BundlesRejected;
					continue;
				}
				if (!decoded) {
					if (!LoggedClientRejectDecodeFail) {
						LoggedClientRejectDecodeFail = true;
						NetMessage("client reject decodeFail bytes=" + std::to_string(received));
					}
					++BundlesRejected;
					continue;
				}
				if (!typeOk) {
					if (!LoggedClientRejectTypeMismatch) {
						LoggedClientRejectTypeMismatch = true;
						NetMessage("client reject typeMismatch type=" + std::to_string(header.Type));
					}
					++BundlesRejected;
					continue;
				}
				if (!tokenMatch || !sourceMatch) {
					if (!LoggedClientRejectTokenOrSource) {
						LoggedClientRejectTokenOrSource = true;
						NetMessage("client reject tokenOrSource tokenMatch=" + std::string(tokenMatch ? "1" : "0") + " sourceMatch=" + std::string(sourceMatch ? "1" : "0"));
					}
					++BundlesRejected;
					continue;
				}
				const bool clientSecure = ClientConnection && ClientConnection->IsSecureControlActive();
				const uint8_t* bundlePayloadPtr = payloadPtr;
				size_t bundlePayloadSize = payloadSize;
				uint32_t secureTick = 0;
				bool hasSecureTick = false;
				if (clientSecure) {
					if (header.Type != static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacketSecure)) {
						++BundlesRejected;
						continue;
					}
					uint8_t direction = 0;
					uint8_t slot = 0;
					const uint8_t* mac = nullptr;
					const uint8_t* innerPayload = nullptr;
					size_t innerSize = 0;
					if (!NetProtocol::DecodeSecureInputPayload(std::span<const uint8_t>(payloadPtr, payloadSize), direction, slot, secureTick, mac, innerPayload, innerSize)) {
						++BundlesRejected;
						continue;
					}
					if (direction != ClientConnection->GetInboundUdpDirection() || slot != ClientConnection->GetAssignedSlot()) {
						++BundlesRejected;
						continue;
					}
					if (ClientConnection->VerifyInboundUdp(secureTick, innerPayload, innerSize, mac) != NetConnection::UdpSecurityStatus::Ok) {
						++BundlesRejected;
						continue;
					}
					bundlePayloadPtr = innerPayload;
					bundlePayloadSize = innerSize;
					hasSecureTick = true;
				} else if (header.Type != static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket)) {
					++BundlesRejected;
					continue;
				}
				NetProtocol::InputBundle bundle;
				if (!NetProtocol::DecodeInputBundlePayload(std::span<const uint8_t>(bundlePayloadPtr, bundlePayloadSize), bundle)) {
					if (!LoggedClientRejectBundleDecode) {
						LoggedClientRejectBundleDecode = true;
						NetMessage("client reject bundleDecode payloadBytes=" + std::to_string(bundlePayloadSize));
					}
					++BundlesRejected;
					continue;
				}
				if (hasSecureTick && bundle.Tick != secureTick) {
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
						NetMessage("client reject tickWindow tick=" + std::to_string(bundle.Tick) + " nextTick=" + std::to_string(NextSimTick) + " delay=" + std::to_string(static_cast<int>(DelayTicks)) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)));
					}
					++BundlesRejected;
					continue;
				}
				NetProtocol::InputBundleRejectReason reason = NetProtocol::InputBundleRejectReason::None;
				if (!NetProtocol::ValidateOrderedBundleFromHost(bundle, HumanMask, bundle.Tick, reason)) {
					if (!LoggedClientRejectNotOrdered) {
						LoggedClientRejectNotOrdered = true;
						NetMessage("client reject notOrdered tick=" + std::to_string(bundle.Tick) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)) + " reason=" + NetProtocol::InputBundleRejectReasonName(reason));
					}
					++BundlesRejected;
					continue;
				}
				ReceivedBundles[bundle.Tick] = bundle;
				if (!LoggedClientAcceptedBundle) {
					LoggedClientAcceptedBundle = true;
					NetMessage("client accepted bundle tick=" + std::to_string(bundle.Tick) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)));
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
			if (!MatchRunning || DesyncPaused || FatalError || HostLost || TickInProgress || Paused || MatchEnded || ReplayFinished) {
				return nullptr;
			}
			if (SessionMode == Mode::Host) {
				if (IsHostTickBlockedByPendingOrder(NextSimTick)) {
					return nullptr;
				}
				auto it = HostReadyBundles.find(NextSimTick);
				return it == HostReadyBundles.end() ? nullptr : &it->second;
			}
			if (SessionMode == Mode::Client) {
				for (const ClientPendingOrder& pending: ClientPendingOrders) {
					if (NextSimTick >= pending.EffectiveTick) {
						return nullptr;
					}
				}
				auto it = ReceivedBundles.find(NextSimTick);
				return it == ReceivedBundles.end() ? nullptr : &it->second;
			}
			if (SessionMode == Mode::Replay) {
				auto it = ReplayBundles.find(NextSimTick);
				return it == ReplayBundles.end() ? nullptr : &it->second;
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
	m_Impl->ZeroPassword();
	m_Impl->Config = config;
	m_Impl->Configured = config.Enabled;
	m_Impl->HostModSyncEnabled = config.AllowModSync;
	if (!config.Enabled) {
		m_Impl->SessionMode = Mode::Offline;
		return;
	}
	m_Impl->SessionMode = config.Mode == static_cast<uint8_t>(Mode::Host) ? Mode::Host : Mode::Client;
	// M2: unified password length cap (UI/crypto/env all 64 bytes) fails closed with a typed visible error.
	if (config.Password.size() > NetCrypto::c_MaxPasswordBytes) {
		m_Impl->ZeroPassword();
		m_Impl->Config = NetLaunchConfig();
		m_Impl->Config.Enabled = false;
		m_Impl->Configured = false;
		m_Impl->FatalError = true;
		m_Impl->LobbyFailure = LobbyFailureReason::ProtocolError;
		m_Impl->LobbyErrorDetail = "password must be at most " + std::to_string(NetCrypto::c_MaxPasswordBytes) + " bytes";
		m_Impl->ErrorDetail = m_Impl->LobbyErrorDetail;
		m_Impl->LobbyUiState = LobbyState::Error;
		m_Impl->HostModSyncEnabled = false;
		return;
	}
	// H2 fail-closed: mod sync negotiation is plaintext during the handshake phase, so it cannot be
	// combined with a secure host policy (RequireEncryption / password). Reject visibly instead of leaking.
	if (m_Impl->SessionMode == Mode::Host && config.AllowModSync && (config.RequireEncryption || !config.Password.empty())) {
		m_Impl->ZeroPassword();
		m_Impl->Config = NetLaunchConfig();
		m_Impl->Config.Enabled = false;
		m_Impl->Configured = false;
		m_Impl->HostModSyncEnabled = false;
		m_Impl->FatalError = true;
		m_Impl->LobbyFailure = LobbyFailureReason::ProtocolError;
		m_Impl->LobbyErrorDetail = "mod sync cannot be combined with encryption or a password (secure mode)";
		m_Impl->ErrorDetail = m_Impl->LobbyErrorDetail;
		m_Impl->LobbyUiState = LobbyState::Error;
		return;
	}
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
	if (!m_Impl->Configured || m_Impl->Started || m_Impl->FatalError) {
		m_Impl->ZeroPassword();
		return;
	}
	ModSync::SweepStaleStaging(System::GetWorkingDirectory() + System::GetModDirectory());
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
	} else if (m_Impl->SessionMode == Mode::Replay) {
		if (!m_Impl->ReplayFinished && !m_Impl->FatalError && m_Impl->MatchRunning) {
			if (m_Impl->NextSimTick >= m_Impl->ReplayEndRecord.FinalTick) {
				m_Impl->FinishReplayTick();
			} else if (m_Impl->GetReadyBundleForNextTick() == nullptr) {
				m_Impl->FailReplay("replay missing bundle at tick " + std::to_string(m_Impl->NextSimTick));
			}
		}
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
	if (m_Impl->SessionMode == Mode::Host) {
		m_Impl->ApplyHostPendingOrders(NowUs());
	} else if (m_Impl->SessionMode == Mode::Client) {
		m_Impl->ApplyClientOrdersDue();
	} else if (m_Impl->SessionMode == Mode::Replay) {
		m_Impl->ApplyReplaySlotOrdersDue();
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
	} else if (m_Impl->SessionMode == Mode::Replay) {
		// Replay bundles stay in the map for deterministic sequential consumption; erase consumed tick.
		m_Impl->ReplayBundles.erase(tick);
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
		NetMessage(std::string(m_Impl->SessionMode == Mode::Host ? "host" : "client") + " beginSimTick tick=" + std::to_string(tick));
	}
	m_Impl->TickInProgress = true;
	m_Impl->Waiting = false;
	m_Impl->WaitingSlotMask = 0;
	m_Impl->StallDeadlineExceeded = false;

	// Capture the local frame for tick T+D once per tick and pipeline it to the host.
	// A slot taken over by deterministic AI/no-input no longer contributes local frames.
	const uint32_t targetTick = tick + static_cast<uint32_t>(m_Impl->DelayTicks);
	PlayerInputFrame localFrame;
	const uint64_t nowUs = NowUs();
	if (m_Impl->SessionMode != Mode::Replay && (m_Impl->HumanMask & static_cast<uint16_t>(1U << m_Impl->LocalSlot)) != 0) {
		m_Impl->CaptureLocalFrame(targetTick, localFrame);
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
	} else if (m_Impl->SessionMode == Mode::Host) {
		m_Impl->TryBuildHostBundles();
	}
	return true;
}

void MultiplayerMan::OnSimTickCompleted() {
	if (!m_Impl->TickInProgress) {
		return;
	}
	const uint32_t completedTick = m_Impl->NextSimTick + 1;
	const uint32_t checksumBoundary = completedTick;
	bool replayChecksumMismatch = false;
	std::string replayMismatchDetail;
	if (checksumBoundary % NetProtocol::c_ChecksumIntervalTicks == 0) {
		const uint64_t hash = DeterminismChecker::ComputeSimStateHash(true);
		m_Impl->LastChecksumHash = hash;
		m_Impl->LastChecksumTick = checksumBoundary;
		if (m_Impl->SessionMode == Mode::Host) {
			m_Impl->HandleHostChecksumComputed(checksumBoundary, hash);
			if (m_Impl->InputLogRecording) {
				NetProtocol::InputLogChecksumRecord record;
				record.Tick = checksumBoundary;
				record.Hash = hash;
				std::vector<uint8_t> payload;
				if (NetProtocol::EncodeInputLogChecksumRecord(record, payload)) {
					m_Impl->AppendInputLogRecord(NetProtocol::InputLogRecordType::Checksum, payload);
				}
			}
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
		} else if (m_Impl->SessionMode == Mode::Replay) {
			auto expectedIt = m_Impl->ReplayExpectedChecksums.find(checksumBoundary);
			if (expectedIt == m_Impl->ReplayExpectedChecksums.end()) {
				replayChecksumMismatch = true;
				replayMismatchDetail = "replay missing expected checksum at tick " + std::to_string(checksumBoundary);
			} else if (expectedIt->second != hash) {
				replayChecksumMismatch = true;
				replayMismatchDetail = "replay checksum mismatch at tick " + std::to_string(checksumBoundary) + " expected=" + std::to_string(expectedIt->second) + " actual=" + std::to_string(hash);
			}
		}
		if (m_Impl->SessionMode == Mode::Host || m_Impl->SessionMode == Mode::Client) {
			// Periodic structured liveness/status marker (one per 60-tick checksum boundary; bounded by log rotation).
			RTE::NetLog::Instance().LogFields(checksumBoundary, "state", {{"side", m_Impl->SessionMode == Mode::Host ? "host" : "client"}, {"state", "Running"}, {"tick", std::to_string(checksumBoundary)}});
		}
	}
	m_Impl->TickInProgress = false;
	m_Impl->NextSimTick = completedTick;
	m_Impl->CompletedSimTicks = completedTick;
	if (replayChecksumMismatch) {
		m_Impl->FailReplay(replayMismatchDetail);
		return;
	}
	if (m_Impl->SessionMode == Mode::Host) {
		m_Impl->ApplyHostPendingOrders(NowUs());
		if (m_Impl->MatchRunning && !m_Impl->MatchEnded && !m_Impl->Paused) {
			m_Impl->TryBuildHostBundles();
		}
	} else if (m_Impl->SessionMode == Mode::Client) {
		m_Impl->ApplyClientOrdersDue();
	} else if (m_Impl->SessionMode == Mode::Replay) {
		m_Impl->ApplyReplaySlotOrdersDue();
		m_Impl->FinishReplayTick();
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
	status.Paused = impl.Paused;
	status.PauseSourceSlot = impl.PauseSourceSlot;
	status.PauseEffectiveTick = impl.PauseEffectiveTick;
	status.MatchEnded = impl.MatchEnded;
	status.EndEffectiveTick = impl.EndEffectiveTick;
	status.SurrenderedMask = impl.SurrenderedMask;
	status.AiControlledMask = impl.AiControlledMask;
	status.NackRequests = impl.NackRequests;
	status.NackRetransmits = impl.NackRetransmits;
	status.RateLimitedMessages = impl.RateLimitedMessages;
	status.GraceTakeovers = impl.GraceTakeovers;
	status.PendingOrders = static_cast<uint32_t>(impl.HostPendingOrders.size() + impl.ClientPendingOrders.size());
	status.OrderBarrierWaiting = !impl.HostPendingOrders.empty() && !impl.MatchEnded;
	status.InputLogRecording = impl.InputLogRecording;
	status.InputLogRecords = impl.InputLogRecords;
	status.InputLogBytes = impl.InputLogBytes;
	status.ReplayActive = impl.ReplayActive;
	status.ReplayMismatch = impl.ReplayMismatch;
	status.ReplayTicks = impl.CompletedSimTicks;
	status.DedicatedHost = impl.Config.DedicatedHost;
	status.BytesSent = impl.BytesSent;
	status.BytesReceived = impl.BytesReceived;
	status.ReplayFinalHash = impl.ReplayFinalHashChecked;
	status.ModSyncActive = impl.SyncState == ModSyncState::OfferPending || impl.SyncState == ModSyncState::Transferring || impl.SyncState == ModSyncState::Installing;
	status.ModSyncStateValue = static_cast<uint8_t>(impl.SyncState);
	status.ModSyncRestartRequired = impl.SyncRestartRequired;
	status.ModSyncFilesCompleted = impl.SyncFilesCompleted;
	status.ModSyncFilesTotal = impl.SyncFilesTotal;
	status.ModSyncBytesCompleted = impl.SyncBytesCompleted;
	status.ModSyncBytesTotal = impl.SyncBytesTotal;
	if (impl.SessionMode == Mode::Host) {
		// Configured policy (PasswordRequired/EncryptionRequired) is distinct from active session facts.
		status.PasswordRequired = !impl.Config.Password.empty();
		status.EncryptionRequired = impl.Config.RequireEncryption;
		for (const auto& peer: impl.Clients) {
			if (peer.Conn && peer.Conn->IsEstablished()) {
				if (peer.Conn->IsSecureControlActive()) {
					status.Encrypted = true;
				}
				if (peer.Conn->WasPasswordAuthenticated()) {
					status.PasswordAuthenticated = true;
				}
			}
		}
	} else if (impl.SessionMode == Mode::Client && impl.ClientConnection) {
		status.Encrypted = impl.ClientConnection->IsSecureControlActive();
		status.PasswordAuthenticated = impl.ClientConnection->WasPasswordAuthenticated();
		status.PasswordRequired = impl.LobbyStateMessage.PasswordRequired || impl.ClientConnection->IsPasswordRequiredByHost();
		status.EncryptionRequired = impl.Config.RequireEncryption || impl.ClientConnection->IsEncryptionRequiredByHost();
	}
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
	if (status.MatchEnded) {
		return "Match ended - rejoin disabled, restart match";
	}
	if (status.Paused) {
		return "Paused by host order (slot " + FormatSlot(status.PauseSourceSlot) + " request)";
	}
	std::string securityLabel;
	if (status.Encrypted) {
		if (status.PasswordAuthenticated) {
			securityLabel = " [ENCRYPTED + PASSWORD]";
		} else if (status.SessionMode == Mode::Client) {
			securityLabel = " [ENCRYPTED - UNAUTHENTICATED HOST]";
		} else {
			securityLabel = " [ENCRYPTED]";
		}
	} else if (status.EncryptionRequired || status.PasswordRequired) {
		securityLabel = " [SECURE HANDSHAKE PENDING]";
	} else {
		securityLabel = " [UNENCRYPTED]";
	}
	if (!status.MatchRunning) {
		if (status.SessionMode == Mode::Host) {
			return "Waiting for players... (" + std::to_string(status.HumanCount) + " humans, " + std::to_string(status.TotalSlots) + " slots)" + securityLabel;
		}
		return "Joining host... (slot " + std::to_string(static_cast<int>(status.LocalSlot) + 1) + ")" + securityLabel;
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
			return message + securityLabel;
		}
		return std::string("Waiting for host bundle (tick ") + std::to_string(status.WaitingTick) + ")" + securityLabel;
	}
	if (status.Encrypted) {
		if (status.PasswordAuthenticated) {
			return std::string("Encrypted + password-authenticated session");
		}
		return status.SessionMode == Mode::Client ? std::string("Encrypted session (unauthenticated host)") : std::string("Encrypted session");
	}
	if (status.EncryptionRequired || status.PasswordRequired) {
		return std::string("UNENCRYPTED session (secure handshake pending/required)");
	}
	return std::string("UNENCRYPTED session");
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
	if (config.Password.size() > NetCrypto::c_MaxPasswordBytes) {
		impl.LobbyFailure = LobbyFailureReason::ProtocolError;
		impl.LobbyErrorDetail = "password must be at most " + std::to_string(NetCrypto::c_MaxPasswordBytes) + " bytes";
		impl.ErrorDetail = impl.LobbyErrorDetail;
		impl.LobbyUiState = LobbyState::Error;
		impl.ZeroPassword();
		return false;
	}
	if (config.AllowModSync && (config.RequireEncryption || !config.Password.empty())) {
		impl.LobbyFailure = LobbyFailureReason::ProtocolError;
		impl.LobbyErrorDetail = "mod sync cannot be combined with encryption or a password (secure mode)";
		impl.ErrorDetail = impl.LobbyErrorDetail;
		impl.LobbyUiState = LobbyState::Error;
		impl.ZeroPassword();
		return false;
	}
	NetLaunchConfig launch;
	launch.Enabled = true;
	launch.Mode = static_cast<uint8_t>(Mode::Host);
	launch.LobbyMode = true;
	launch.Port = (config.Port >= 1) ? config.Port : NetProtocol::c_DefaultPort;
	const uint8_t requestedSlots = config.TotalSlots != 0 ? config.TotalSlots : config.MaxPlayers;
	launch.Slots = std::clamp<uint8_t>(requestedSlots, 2, NetProtocol::c_MaxPlayers);
	launch.Humans = std::clamp<uint8_t>(config.MaxPlayers, 2, launch.Slots);
	launch.PlayerName = config.HostName;
	launch.ActivityType = config.ActivityType.empty() ? "NetGameActivity" : config.ActivityType;
	launch.ActivityName = config.ActivityName.empty() ? "Net Test" : config.ActivityName;
	launch.ScenarioName = config.ScenarioName.empty() ? "Net Test Arena" : config.ScenarioName;
	launch.DedicatedHost = config.DedicatedHost;
	launch.AutoStart = config.AutoStart;
	launch.RequireEncryption = config.RequireEncryption;
	launch.Password = config.Password; // In-memory only; wiped from launch after Configure copies it.
	launch.InputLogPath = config.InputLogPath;
	launch.AllowModSync = config.AllowModSync;
	Configure(launch);
	NetCrypto::WipeString(launch.Password);
	impl.ResetLobbyState();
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
		impl.ErrorDetail = impl.LobbyErrorDetail;
		impl.LobbyUiState = LobbyState::Error;
		impl.ZeroPassword();
		return false;
	}
	if (config.Password.size() > NetCrypto::c_MaxPasswordBytes) {
		impl.LobbyFailure = LobbyFailureReason::ProtocolError;
		impl.LobbyErrorDetail = "password must be at most " + std::to_string(NetCrypto::c_MaxPasswordBytes) + " bytes";
		impl.ErrorDetail = impl.LobbyErrorDetail;
		impl.LobbyUiState = LobbyState::Error;
		impl.ZeroPassword();
		return false;
	}
	const std::string luaStateError = impl.LocalLuaStateCountError(SimConfig::c_DeterministicLuaStateCount);
	if (!luaStateError.empty()) {
		impl.LobbyFailure = LobbyFailureReason::Refused;
		impl.LobbyErrorDetail = luaStateError;
		impl.ErrorDetail = impl.LobbyErrorDetail;
		impl.LobbyUiState = LobbyState::Error;
		impl.ZeroPassword();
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
	launch.Password = config.Password; // In-memory only; wiped from launch after Configure copies it.
	Configure(launch);
	NetCrypto::WipeString(launch.Password);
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
	snapshot.PasswordRequired = impl.LobbyStateMessage.PasswordRequired || (impl.SessionMode == Mode::Host && !impl.Config.Password.empty());
	snapshot.EncryptionRequired = impl.Config.RequireEncryption;
	if (impl.SessionMode == Mode::Host) {
		// Host: PasswordRequired/EncryptionRequired are configured policy; Encrypted/PasswordAuthenticated
		// reflect active established peer sessions (false before a client completes the handshake).
		for (const auto& peer: impl.Clients) {
			if (peer.Conn && peer.Conn->IsEstablished()) {
				if (peer.Conn->IsSecureControlActive()) {
					snapshot.Encrypted = true;
				}
				if (peer.Conn->WasPasswordAuthenticated()) {
					snapshot.PasswordAuthenticated = true;
				}
			}
		}
	} else if (impl.SessionMode == Mode::Client && impl.ClientConnection) {
		snapshot.Encrypted = impl.ClientConnection->IsSecureControlActive();
		snapshot.PasswordAuthenticated = impl.ClientConnection->WasPasswordAuthenticated();
		snapshot.PasswordRequired = snapshot.PasswordRequired || impl.ClientConnection->IsPasswordRequiredByHost();
		snapshot.EncryptionRequired = snapshot.EncryptionRequired || impl.ClientConnection->IsEncryptionRequiredByHost();
	}
	snapshot.ActivityType = impl.LobbyStateMessage.ActivityType;
	snapshot.ActivityName = impl.LobbyStateMessage.ActivityName;
	snapshot.ScenarioName = impl.LobbyStateMessage.ScenarioName;
	snapshot.Failure = impl.LobbyFailure;
	snapshot.ErrorDetail = !impl.LobbyErrorDetail.empty() ? impl.LobbyErrorDetail : impl.ErrorDetail;
	snapshot.LocalManifestDigest = impl.LocalManifestHex;
	snapshot.ModMismatchCount = impl.ModMismatchCount;
	snapshot.ModMismatchDetail = impl.ModMismatchDetail;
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
	if (spectator) {
		// Phase 10 restart-only fallback: spectators are disabled; visible typed detail, no roster change.
		impl.LobbyFailure = LobbyFailureReason::Refused;
		impl.LobbyErrorDetail = SpectatorPolicyReasonText();
		return false;
	}
	const NetProtocol::LobbyRosterEntry before = *entry;
	if (slot == 0) {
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
			impl.LobbyErrorDetail = SpectatorPolicyReasonText();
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
		if (impl.HostConfigSent || impl.LobbyStateMessage.Started) {
			return false; // Post-start: no lobby edit is possible, leave failure/detail untouched.
		}
		if (spectator) {
			// Phase 10 restart-only fallback: spectators are disabled; visible typed detail, no roster change.
			impl.LobbyFailure = LobbyFailureReason::Refused;
			impl.LobbyErrorDetail = SpectatorPolicyReasonText();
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
	if (impl.SessionMode != Mode::Client || !impl.ClientConnection || !impl.ClientConnection->IsEstablished() || impl.LobbyStateMessage.Started) {
		return false; // No editable client lobby: leave failure/detail untouched.
	}
	if (spectator) {
		// Phase 10 restart-only fallback: spectators are disabled client-side too (no request sent).
		impl.LobbyFailure = LobbyFailureReason::Refused;
		impl.LobbyErrorDetail = SpectatorPolicyReasonText();
		return false;
	}
	return impl.SendLobbyClientUpdate(allFlags, ready, team, colorIndex, false, normalizedName);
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

const char* MultiplayerMan::RejoinPolicyReasonText() {
	return "rejoin disabled: restart-only fallback (Phase 10); host must restart the match";
}

const char* MultiplayerMan::SpectatorPolicyReasonText() {
	return "spectators are disabled (restart-only rejoin fallback; Phase 10)";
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
			return "Password required (enter the join password in the browser)";
		case LobbyFailureReason::AuthFailed:
			return "Authentication failed (wrong password or host failed authentication)";
		case LobbyFailureReason::EncryptionRequired:
			return "Host requires an encrypted session (secure client required)";
		case LobbyFailureReason::Refused:
			return "Connection refused by host";
		case LobbyFailureReason::ProtocolError:
			return "Protocol error";
		case LobbyFailureReason::ShuttingDown:
			return "Host is starting or shutting down (rejoin disabled: restart-only fallback, Phase 10)";
		case LobbyFailureReason::HostLost:
			return "Host closed the lobby";
		case LobbyFailureReason::StartFailed:
			return "Match start failed";
		default:
			return "Connection failed";
	}
}

bool MultiplayerMan::RequestMatchAction(MatchAction action) {
	Impl& impl = *m_Impl;
	const uint8_t actionValue = static_cast<uint8_t>(action);
	if (actionValue >= static_cast<uint8_t>(NetProtocol::MatchControlAction::Count)) {
		return false;
	}
	if (impl.SessionMode == Mode::Host) {
		if (!impl.MatchRunning || impl.MatchEnded || impl.FatalError || impl.DesyncPaused) {
			return false;
		}
		return impl.HostIssueMatchControlOrder(actionValue, impl.LocalSlot);
	}
	if (impl.SessionMode == Mode::Client) {
		if (!impl.ClientConnection || !impl.ClientConnection->IsEstablished() || !impl.MatchRunning || impl.MatchEnded || impl.FatalError || impl.DesyncPaused) {
			return false;
		}
		const uint64_t nowUs = NowUs();
		if (!impl.ClientOrderRequestLimiter.Consume(nowUs, 1)) {
			++impl.RateLimitedMessages;
			return false;
		}
		NetProtocol::MatchControlRequestMessage request;
		request.Action = actionValue;
		request.Slot = impl.LocalSlot;
		request.Reserved = 0;
		request.ClientSequence = impl.NextClientRequestSequence++;
		if (request.ClientSequence == 0) {
			request.ClientSequence = impl.NextClientRequestSequence++;
		}
		std::vector<uint8_t> payload;
		if (!NetProtocol::EncodeMatchControlRequestPayload(request, payload)) {
			return false;
		}
		const bool sent = impl.ClientConnection->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::MatchControlRequest), payload);
		if (sent) {
			RTE::NetLog::Instance().LogFields(impl.NextSimTick, "order_request", {{"action", NetProtocol::MatchControlActionName(static_cast<NetProtocol::MatchControlAction>(actionValue))}, {"seq", std::to_string(request.ClientSequence)}});
		}
		return sent;
	}
	return false;
}

bool MultiplayerMan::IsMatchPaused() const {
	return m_Impl->Paused;
}

bool MultiplayerMan::IsMatchEnded() const {
	return m_Impl->MatchEnded;
}

uint16_t MultiplayerMan::GetAiControlledMask() const {
	return m_Impl->AiControlledMask;
}

uint16_t MultiplayerMan::GetSurrenderedMask() const {
	return m_Impl->SurrenderedMask;
}

bool MultiplayerMan::StartInputLogRecording(const std::string& path) {
	Impl& impl = *m_Impl;
	if (impl.SessionMode != Mode::Host || path.empty()) {
		return false;
	}
	impl.Config.InputLogPath = path;
	if (impl.MatchRunning && impl.HasStartConfig) {
		return impl.StartInputLogRecordingInternal(path);
	}
	impl.InputLogPath = path;
	return true;
}

void MultiplayerMan::StopInputLogRecording() {
	if (!m_Impl) {
		return;
	}
	m_Impl->StopInputLogRecordingInternal();
}

bool MultiplayerMan::StartReplay(const std::string& path, std::string& outError) {
	if (!m_Impl) {
		outError = "no multiplayer manager";
		return false;
	}
	return m_Impl->StartReplayInternal(path, outError);
}

bool MultiplayerMan::ReadInputLogSeed(const std::string& path, uint32_t& outSeed, std::string& outError) {
	outSeed = 0;
	outError.clear();
	std::ifstream file(path, std::ios::in | std::ios::binary);
	if (!file) {
		outError = "failed to open input log";
		return false;
	}
	const size_t probeBytes = 65536;
	std::vector<uint8_t> data(probeBytes);
	file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
	const std::streamsize got = file.gcount();
	if (got <= 0) {
		outError = "empty input log";
		return false;
	}
	data.resize(static_cast<size_t>(got));
	NetProtocol::InputLogHeader header;
	size_t consumed = 0;
	if (!NetProtocol::DecodeInputLogHeader(std::span<const uint8_t>(data.data(), data.size()), header, consumed)) {
		outError = "invalid input log header";
		return false;
	}
	outSeed = header.StartConfig.Seed;
	return true;
}

bool MultiplayerMan::IsReplayActive() const {
	return m_Impl->ReplayActive;
}

bool MultiplayerMan::HasReplayMismatch() const {
	return m_Impl->ReplayMismatch;
}

bool MultiplayerMan::IsReplayFinished() const {
	return m_Impl->ReplayFinished;
}

std::string MultiplayerMan::GetReplayError() const {
	if (m_Impl->ReplayError.empty()) {
		return m_Impl->ErrorDetail;
	}
	return m_Impl->ReplayError;
}

void MultiplayerMan::Destroy() {
	if (!m_Impl) {
		return;
	}
	const bool networkedSession = m_Impl->SessionMode == Mode::Host || m_Impl->SessionMode == Mode::Client;
	m_Impl->StopInputLogRecordingInternal();
	if (networkedSession) {
		// tx/rx bytes cover the UDP input lane only (TCP control traffic is not counted); max_* are observed
		// wire sizes measured on the host path, distinct from the computed protocol maxima.
		RTE::NetLog::Instance().LogFields(m_Impl->CompletedSimTicks, "net_metrics", {{"tx_bytes", std::to_string(m_Impl->BytesSent)}, {"rx_bytes", std::to_string(m_Impl->BytesReceived)}, {"bytes_scope", "udp_input_lane"}, {"ticks", std::to_string(m_Impl->CompletedSimTicks)}, {"bundles_sent", std::to_string(m_Impl->BundlesSent)}, {"bundles_received", std::to_string(m_Impl->BundlesReceived)}, {"nack_sent", std::to_string(m_Impl->NackRequests)}, {"nack_retransmits", std::to_string(m_Impl->NackRetransmits)}, {"rate_limited", std::to_string(m_Impl->RateLimitedMessages)}, {"grace_takeovers", std::to_string(m_Impl->GraceTakeovers)}, {"max_udp_sent_bytes", std::to_string(m_Impl->MaxUdpPacketBytesSent)}, {"max_bundle_payload_bytes", std::to_string(m_Impl->MaxBundlePayloadBytesSent)}});
	}
	m_Impl->HostDiscoveryLockRequested = false;
	m_Impl->StopDiscoveryInternal();
	m_Impl->UpdateMulticastLock();
	m_Impl->ZeroPassword();
	m_Impl->ShuttingDown = true;
	m_Impl->LeaveLockstepIfActive();
	// Best-effort shutdown notice only when the session did not end via End. Normal completion leaves
	// MatchRunning true so peers exit together, and a clean MatchEnded session keeps sockets in a bounded
	// grace (clients apply End and close first) instead of sending Disconnect that could race the End order.
	if (!m_Impl->MatchRunning && !m_Impl->MatchEnded) {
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
		const uint64_t deadlineUs = NowUs() + c_HostPostEndGraceUs;
		for (;;) {
			const uint64_t nowUs = NowUs();
			if (m_Impl->MatchEnded && !m_Impl->FatalError && !m_Impl->DesyncPaused) {
				// Post-End convergence: keep servicing NACK/resend/cached bundles and erase closed clients.
				m_Impl->PollHost(nowUs);
				if (m_Impl->Clients.empty()) {
					break;
				}
			} else {
				bool anyPeerOpen = false;
				for (Impl::HostPeer& peer: m_Impl->Clients) {
					if (peer.Conn) {
						peer.Conn->UpdateAt(nowUs);
						if (peer.Conn->IsEstablished() || peer.Conn->GetState() == NetConnection::State::Closing) {
							anyPeerOpen = true;
						}
					}
				}
				if (!anyPeerOpen) {
					break;
				}
			}
			if (nowUs >= deadlineUs) {
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
	}
	m_Impl->CloseAll();
	m_Impl->Started = false;
}

// ---- Phase 8 Mod Manifest & Verified Sync API ----

const char* MultiplayerMan::ModSyncStateName(ModSyncState state) {
	switch (state) {
		case ModSyncState::Idle:
			return "Idle";
		case ModSyncState::WaitingForOffer:
			return "WaitingForOffer";
		case ModSyncState::OfferPending:
			return "OfferPending";
		case ModSyncState::Transferring:
			return "Transferring";
		case ModSyncState::Installing:
			return "Installing";
		case ModSyncState::CompletedRestartRequired:
			return "CompletedRestartRequired";
		case ModSyncState::Declined:
			return "Declined";
		case ModSyncState::Failed:
			return "Failed";
		default:
			return "Unknown";
	}
}

void MultiplayerMan::RefreshModManifest(bool forceRecompute) {
	if (!m_Impl) {
		return;
	}
	m_Impl->EnsureLocalManifest(forceRecompute, true);
}

std::string MultiplayerMan::GetLocalManifestDigestHex() const {
	if (!m_Impl) {
		return std::string();
	}
	return m_Impl->LocalManifestHex;
}

bool MultiplayerMan::IsModSyncEnabled() const {
	return m_Impl && m_Impl->HostModSyncEnabled;
}

void MultiplayerMan::SetModSyncEnabled(bool enabled) {
	if (!m_Impl) {
		return;
	}
	if (enabled && (m_Impl->Config.RequireEncryption || !m_Impl->Config.Password.empty())) {
		// H2 fail-closed: plaintext mod sync cannot be combined with a secure host policy. Refuse to
		// enable it and keep the flag/config snapshot consistent (disabled) at every layer.
		m_Impl->HostModSyncEnabled = false;
		m_Impl->Config.AllowModSync = false;
		RTE::NetLog::Instance().LogFields(0, "mod_sync_blocked", {{"reason", "secure_mode"}});
		return;
	}
	m_Impl->HostModSyncEnabled = enabled;
	m_Impl->Config.AllowModSync = enabled;
}

ModSyncSnapshot MultiplayerMan::GetModSyncSnapshot() const {
	ModSyncSnapshot snapshot;
	if (!m_Impl) {
		return snapshot;
	}
	const Impl& impl = *m_Impl;
	if (impl.SessionMode == Mode::Host) {
		const Impl::HostPeer* syncPeer = nullptr;
		for (const Impl::HostPeer& peer: impl.Clients) {
			if (peer.ModSyncPending) {
				syncPeer = &peer;
				break;
			}
		}
		if (syncPeer == nullptr) {
			snapshot.State = ModSyncState::Idle;
			snapshot.IsHost = impl.HostModSyncEnabled;
			snapshot.StatusText = impl.HostModSyncEnabled ? "Mod sync enabled (waiting for a mismatched peer)" : std::string();
			return snapshot;
		}
		snapshot.IsHost = true;
		snapshot.OfferActive = syncPeer->ModSyncOfferSent && !syncPeer->ModSyncCompleteReceived;
		snapshot.SessionId = syncPeer->ModSyncSessionId;
		snapshot.FilesTotal = syncPeer->ModSyncTotalFiles;
		snapshot.BytesTotal = syncPeer->ModSyncTotalBytes;
		snapshot.FilesCompleted = syncPeer->ModSyncFilesVerified;
		snapshot.BytesCompleted = syncPeer->ModSyncBytesVerified;
		snapshot.PreviewComplete = syncPeer->ModSyncOfferSent && syncPeer->ModSyncPreviewNextModule >= syncPeer->ModSyncOfferModules.size();
		if (!syncPeer->ModSyncOfferSent) {
			snapshot.State = ModSyncState::WaitingForOffer;
			snapshot.StatusText = "Manifest mismatch with slot " + FormatSlot(syncPeer->Slot) + "; requesting manifest for opt-in sync";
		} else if (!syncPeer->ModSyncAccepted) {
			snapshot.State = ModSyncState::OfferPending;
			snapshot.StatusText = "Sync offer sent to slot " + FormatSlot(syncPeer->Slot) + "; waiting for client decision";
		} else if (syncPeer->ModSyncCompleteReceived) {
			snapshot.State = ModSyncState::CompletedRestartRequired;
			snapshot.StatusText = "Mods synced; client must restart and rejoin";
		} else {
			snapshot.State = ModSyncState::Transferring;
			snapshot.StatusText = "Sending mods to slot " + FormatSlot(syncPeer->Slot) + "...";
		}
		for (size_t index = 0; index < syncPeer->ModSyncOfferModules.size(); ++index) {
			const NetProtocol::ModSyncOfferModule& offerModule = syncPeer->ModSyncOfferModules[index];
			ModSyncModuleInfo info;
			info.Name = offerModule.Name;
			info.OverwriteNeeded = offerModule.OverwriteNeeded;
			info.FileCount = offerModule.FileCount;
			info.TotalBytes = offerModule.TotalBytes;
			info.DigestHex = Sha256::ToHex(offerModule.Digest);
			if (index < syncPeer->ModSyncAcceptedModules.size()) {
				info.Decided = syncPeer->ModSyncAccepted || syncPeer->ModSyncDeclinedModules[index];
				info.Accepted = syncPeer->ModSyncAcceptedModules[index];
			}
			info.PreviewComplete = syncPeer->ModSyncOfferSent && index < syncPeer->ModSyncPreviewNextModule;
			snapshot.Modules.push_back(std::move(info));
		}
		return snapshot;
	}
	snapshot.IsHost = false;
	snapshot.State = impl.SyncState;
	snapshot.OfferActive = impl.SyncState == ModSyncState::OfferPending || impl.SyncState == ModSyncState::Transferring || impl.SyncState == ModSyncState::Installing;
	snapshot.SessionId = impl.SyncSessionId;
	snapshot.FilesTotal = impl.SyncFilesTotal;
	snapshot.FilesCompleted = impl.SyncFilesCompleted;
	snapshot.BytesTotal = impl.SyncBytesTotal;
	snapshot.BytesCompleted = impl.SyncBytesCompleted;
	snapshot.StatusText = impl.SyncStatusText;
	snapshot.ErrorDetail = impl.SyncErrorDetail;
	snapshot.RestartRequired = impl.SyncRestartRequired;
	bool allPreviewsComplete = !impl.SyncModules.empty();
	for (const Impl::ClientSyncModule& module: impl.SyncModules) {
		ModSyncModuleInfo info;
		info.Name = module.Offer.Name;
		info.OverwriteNeeded = module.OverwriteNeeded;
		info.Accepted = module.Accepted;
		info.Decided = module.Decided;
		info.FileCount = module.Offer.FileCount;
		info.TotalBytes = module.Offer.TotalBytes;
		info.DigestHex = Sha256::ToHex(module.Offer.Digest);
		const size_t previewCount = std::min<size_t>(module.PreviewFiles.size(), NetProtocol::c_MaxSyncModulePreviewEntries);
		info.PreviewFiles.reserve(previewCount);
		for (size_t index = 0; index < previewCount; ++index) {
			const NetProtocol::ModSyncFileEntry& entry = module.PreviewFiles[index];
			info.PreviewFiles.push_back(entry.Path + " (" + std::to_string(entry.Size) + " bytes)");
		}
		info.PreviewComplete = module.PreviewComplete;
		info.PreviewTruncated = module.PreviewReceived && previewCount > 0 && module.Offer.FileCount > previewCount;
		if (!module.PreviewComplete) {
			allPreviewsComplete = false;
		}
		snapshot.Modules.push_back(std::move(info));
	}
	snapshot.PreviewComplete = allPreviewsComplete;
	return snapshot;
}

bool MultiplayerMan::AcceptModSync(bool allowOverwrite) {
	Impl& impl = *m_Impl;
	if (!impl.ClientConnection || impl.SyncState != ModSyncState::OfferPending) {
		return false;
	}
	if (!impl.AllClientPreviewsComplete()) {
		return false; // Pre-consent file-list preview must be complete before accepting.
	}
	for (Impl::ClientSyncModule& module: impl.SyncModules) {
		if (!module.Decided) {
			module.Decided = true;
			module.Accepted = !(module.OverwriteNeeded && !allowOverwrite);
			module.Declined = !module.Accepted;
			module.OverwriteConsent = module.Accepted && module.OverwriteNeeded && allowOverwrite;
		}
		if (module.Accepted && module.OverwriteNeeded && !module.OverwriteConsent) {
			module.Accepted = false;
			module.Declined = true;
		}
	}
	return impl.ClientSendAcceptDecisions(NowUs());
}

bool MultiplayerMan::DeclineModSync() {
	Impl& impl = *m_Impl;
	if (!impl.ClientConnection || impl.SyncState != ModSyncState::OfferPending) {
		return false;
	}
	return impl.ClientDeclineInternal("declined by user", NowUs());
}

bool MultiplayerMan::SetModSyncModuleDecision(const std::string& moduleName, bool accept, bool overwriteConsent) {
	Impl& impl = *m_Impl;
	if (impl.SyncState != ModSyncState::OfferPending) {
		return false;
	}
	for (Impl::ClientSyncModule& module: impl.SyncModules) {
		if (module.Offer.Name != moduleName) {
			continue;
		}
		if (module.OverwriteNeeded && accept && !overwriteConsent) {
			return false;
		}
		module.Decided = true;
		module.Accepted = accept;
		module.Declined = !accept;
		module.OverwriteConsent = accept && overwriteConsent;
		return true;
	}
	return false;
}
