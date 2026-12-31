#pragma once

#include "PlayerInputFrame.h"
#include "Singleton.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#define g_MultiplayerMan MultiplayerMan::Instance()

namespace RTE {

	/// Direct-IP launch configuration parsed from command-line arguments.
	struct NetLaunchConfig {
		bool Enabled = false; //!< Whether a direct-IP host/join session was requested.
		uint8_t Mode = 0; //!< 0 offline, 1 host, 2 client (matches MultiplayerMan::Mode values).
		uint16_t Port = 47600; //!< Shared TCP/UDP port (default 47600).
		bool HostPortExplicit = false; //!< Whether -net-host carried an explicit port value.
		std::string JoinHostPort; //!< -net-join value ("ip" or "ip:port").
		uint8_t Slots = 2; //!< Total active logical slots (2..16).
		uint8_t Humans = 2; //!< Desired human peers including host (2..Slots).
		std::string PlayerName; //!< Local player name (<=24 UTF-8 bytes after normalization).
		std::string ActivityType = "NetGameActivity"; //!< Network-compatible Activity class name.
		std::string ActivityName = "Net Test"; //!< Activity preset name.
		std::string ScenarioName = "Net Test Arena"; //!< Scenario/scene preset name.
		uint64_t JoinTimeoutMs = 15000; //!< Lobby join/start timeout in milliseconds.
		bool LobbyMode = false; //!< Phase 6 manual lobby mode (host start from lobby; deferred scenario selection).
		bool DedicatedHost = false; //!< Phase 7 `-host` dedicated headless host mode (lobby/autostart).
		bool AutoStart = false; //!< Dedicated host starts the lobby match once configured clients are connected.
		bool RequireEncryption = false; //!< `-require-encryption` Phase 9: host requires AEAD control + UDP MAC (rejects plaintext clients).
		std::string Password; //!< Phase 9 in-memory password from env/UI only (never logged/persisted/argv).
		std::string InputLogPath; //!< `-net-record-input <path>` host input log output path.
		bool AllowModSync = false; //!< Phase 8 `-net-sync-mods`: host offers explicit opt-in verified mod sync on digest mismatch.
	};

	/// Per-slot roster metadata exposed to NetGameActivity (no transport types).
	struct NetRosterEntry {
		uint8_t Slot = 0;
		bool Active = false;
		bool Human = false;
		bool Remote = false;
		uint8_t Team = 0;
		uint8_t ColorIndex = 0;
		uint8_t ControlMode = 0; //!< NetProtocol::SlotControlMode value: 0 Human, 1 AI (deterministic AI controller), 2 NoInput (controller disabled).
		std::string PlayerName;
	};

	/// Phase 6 high-level lobby/browser state exposed to MultiplayerMenuGUI (no transport types).
	enum class LobbyState : uint8_t {
		Idle = 0,
		Hosting,
		Joining,
		InLobby,
		Starting,
		InMatch,
		Error
	};

	/// Typed lobby/join failure reasons shown to the player.
	enum class LobbyFailureReason : uint8_t {
		None = 0,
		Timeout = 1,
		VersionMismatch = 2,
		GameVersionMismatch = 3,
		ActivityMismatch = 4,
		ScenarioMismatch = 5,
		ModMismatch = 6,
		Full = 7,
		PasswordRequired = 8,
		AuthFailed = 9,
		Refused = 10,
		ProtocolError = 11,
		ShuttingDown = 12,
		HostLost = 13,
		StartFailed = 14,
		EncryptionRequired = 15
	};

	/// One lobby roster slot as rendered by the lobby UI.
	struct LobbySlotInfo {
		uint8_t Slot = 0;
		bool Active = false;
		bool Human = false;
		bool Remote = false;
		bool Ready = false;
		bool Spectator = false;
		bool IsLocal = false;
		bool IsHost = false;
		uint8_t Team = 0;
		uint8_t ColorIndex = 0;
		std::string PlayerName;
	};

	/// Snapshot of lobby state for polling UI.
	struct LobbySnapshot {
		LobbyState State = LobbyState::Idle;
		bool IsHost = false;
		bool Started = false;
		bool MatchRunning = false;
		bool PasswordRequired = false;
		bool EncryptionRequired = false; //!< Phase 9 host configured/policy requires encryption (configured, not necessarily active yet).
		bool Encrypted = false; //!< Phase 9 AEAD control + UDP MAC session active for an established peer/self (active fact).
		bool PasswordAuthenticated = false; //!< Phase 9 password challenge-response succeeded on an established session (active fact; host authenticates only in password mode).
		uint8_t LocalSlot = 0;
		uint8_t MaxPlayers = 2;
		uint8_t TotalSlots = 2;
		uint32_t Revision = 0;
		uint32_t RejectedJoins = 0; //!< Number of admission handshakes rejected (Full/PasswordRequired/etc) this lobby session.
		std::string ActivityType;
		std::string ActivityName;
		std::string ScenarioName;
		std::array<LobbySlotInfo, Players::MaxPlayerCount> Slots{};
		LobbyFailureReason Failure = LobbyFailureReason::None;
		std::string ErrorDetail;
		// Phase 8 manifest/mismatch status.
		std::string LocalManifestDigest; //!< Local active-module SHA-256 digest (hex).
		uint32_t ModMismatchCount = 0; //!< Observed peer manifest mismatches this lobby/session.
		std::string ModMismatchDetail; //!< Bounded per-peer mismatch summary/diff text.
	};

	/// Phase 8 mod-sync UI state (host offers; client accepts/declines and transfers).
	enum class ModSyncState : uint8_t {
		Idle = 0,
		WaitingForOffer,
		OfferPending,
		Transferring,
		Installing,
		CompletedRestartRequired,
		Declined,
		Failed
	};

	struct ModSyncModuleInfo {
		std::string Name;
		bool OverwriteNeeded = false;
		bool Accepted = false;
		bool Decided = false;
		uint32_t FileCount = 0;
		uint64_t TotalBytes = 0;
		std::string DigestHex;
		std::vector<std::string> PreviewFiles; //!< Bounded pre-consent file list lines (path + size), max 16 entries.
		bool PreviewTruncated = false; //!< True when received PreviewFiles show only the first entries of FileCount.
		bool PreviewComplete = false; //!< True once this module's pre-consent preview file list has been received.
	};

	struct ModSyncSnapshot {
		ModSyncState State = ModSyncState::Idle;
		bool IsHost = false;
		bool OfferActive = false;
		uint32_t SessionId = 0;
		uint32_t FilesTotal = 0;
		uint32_t FilesCompleted = 0;
		uint64_t BytesTotal = 0;
		uint64_t BytesCompleted = 0;
		std::vector<ModSyncModuleInfo> Modules;
		std::string StatusText;
		std::string ErrorDetail;
		bool RestartRequired = false;
		bool PreviewComplete = false; //!< Client: every offered module's pre-consent preview list has been received; Accept is gated on this.
	};

	/// Host lobby setup configuration (password is in memory only; never logged or persisted).
	/// Phase 9: a non-empty Password enables challenge-response authentication and secure (AEAD) mode;
	/// RequireEncryption can also require encryption without a password.
	struct LobbyHostConfig {
		uint16_t Port = 47600;
		uint8_t MaxPlayers = 16; //!< Desired human peers including host (2..TotalSlots); legacy lobby GUI uses this as total slots when TotalSlots==0.
		uint8_t TotalSlots = 0; //!< Total active logical slots 2..16; 0 means use MaxPlayers (Phase 6 GUI default).
		std::string HostName;
		std::string Password;
		std::string ActivityType = "NetGameActivity";
		std::string ActivityName = "Net Test";
		std::string ScenarioName = "Net Test Arena";
		bool DedicatedHost = false; //!< Phase 7 dedicated headless host mode.
		bool AutoStart = false; //!< Dedicated host autostarts when configured clients connect.
		bool RequireEncryption = false; //!< Phase 9: require AEAD control + UDP MAC (rejects plaintext clients with EncryptionRequired).
		std::string InputLogPath; //!< `-net-record-input <path>` preserved into launch config.
		bool AllowModSync = false; //!< Phase 8: host offers opt-in verified mod sync to mismatched clients.
	};

	/// Client join configuration.
	struct LobbyJoinConfig {
		std::string Address; //!< "ip" or "ip:port".
		uint16_t DefaultPort = 47600;
		std::string PlayerName;
		std::string Password; //!< Phase 9 in-memory join password (challenge-response proof; never sent on wire/logged).
		std::string ActivityType = "NetGameActivity";
		std::string ActivityName = "Net Test";
		std::string ScenarioName = "Net Test Arena";
		uint64_t TimeoutMs = 15000;
	};

	/// One LAN-discovered host entry.
	struct DiscoveredHost {
		std::string Address; //!< Dotted-quad IPv4 source address.
		uint16_t Port = 0; //!< Host game port.
		std::string HostName;
		std::string GameVersion;
		std::string ActivityType;
		std::string ActivityName;
		std::string ScenarioName;
		uint8_t PlayerCount = 0;
		uint8_t MaxPlayers = 0;
		bool PasswordRequired = false;
		uint64_t LastSeenUs = 0; //!< Internal monotonic timestamp refreshed on each verified response; entries expire after TTL.
	};

	/// One received chat line.
	struct NetChatEntry {
		uint32_t Id = 0;
		uint8_t Scope = 0; //!< 0 all, 1 team.
		uint8_t SenderSlot = 0;
		std::string SenderName;
		std::string Text;
		uint32_t Revision = 0;
	};

	/// Process-wide lockstep session manager. Owns host/client session state, tick scheduling, host-ordered
	/// input bundle exchange over UDP, TCP start/checksum control messages, stall/desync/host-loss detection
	/// and status reporting. Has no GUI dependencies; transport types stay private in the .cpp.
	class MultiplayerMan : public Singleton<MultiplayerMan> {

	public:
		enum class Mode : uint8_t {
			Offline = 0,
			Host = 1,
			Client = 2,
			Replay = 3
		};

		/// Public match action request values (aligned with NetProtocol::MatchControlAction).
		enum class MatchAction : uint8_t {
			Pause = 0,
			Resume = 1,
			Surrender = 2,
			End = 3
		};

		/// Snapshot of session/network status for overlays, logs and tests.
		struct Status {
			bool NetEnabled = false;
			Mode SessionMode = Mode::Offline;
			uint8_t SessionState = 0; //!< NetProtocol::SessionState value.
			uint8_t LocalSlot = 0;
			uint8_t TotalSlots = 0;
			uint8_t HumanCount = 0;
			uint8_t DelayTicks = 0;
			bool MatchRunning = false;
			bool TickReady = false;
			bool TickInProgress = false;
			bool Waiting = false;
			uint16_t WaitingSlotMask = 0;
			uint32_t WaitingTick = 0;
			uint32_t CompletedSimTicks = 0;
			bool DesyncPaused = false;
			uint32_t DesyncTick = 0;
			uint8_t DesyncReporterSlot = 0;
			uint8_t DesyncOffendingSlot = 0;
			uint64_t DesyncHostHash = 0;
			uint64_t DesyncPeerHash = 0;
			bool HostLost = false;
			bool FatalError = false;
			std::string ErrorDetail;
			uint32_t RttMicroseconds = 0;
			uint32_t JitterMicroseconds = 0;
			uint32_t BundlesSent = 0;
			uint32_t BundlesReceived = 0;
			uint32_t BundlesRejected = 0;
			uint32_t ChecksumsCompared = 0;
			uint32_t ChecksumMismatches = 0;
			uint32_t ChecksumTick = 0;
			uint64_t LastChecksumHash = 0;
			uint32_t WaitElapsedMs = 0;
			bool StallDeadlineExceeded = false;
			// Phase 7 hardening status.
			bool Paused = false; //!< Match paused by a reliable MatchControlOrder.
			uint8_t PauseSourceSlot = 0;
			uint32_t PauseEffectiveTick = 0;
			bool MatchEnded = false; //!< Match ended cleanly by an End order (or replay completion).
			uint32_t EndEffectiveTick = 0;
			uint16_t SurrenderedMask = 0; //!< Slots that surrendered.
			uint16_t AiControlledMask = 0; //!< Slots taken over by deterministic AI/no-input.
			uint32_t NackRequests = 0;
			uint32_t NackRetransmits = 0;
			uint32_t RateLimitedMessages = 0;
			uint32_t GraceTakeovers = 0;
			uint32_t PendingOrders = 0;
			bool OrderBarrierWaiting = false;
			bool InputLogRecording = false;
			uint32_t InputLogRecords = 0;
			uint64_t InputLogBytes = 0;
			bool ReplayActive = false;
			bool ReplayMismatch = false;
			uint32_t ReplayTicks = 0;
			bool DedicatedHost = false;
			bool Encrypted = false; //!< Phase 9 secure session (AEAD control + UDP MAC) active for an established peer/self.
			bool PasswordAuthenticated = false; //!< Phase 9 password challenge-response succeeded (active; host authenticated only in password mode).
			bool PasswordRequired = false; //!< Phase 9 local/host policy configured a password (configured, not active state).
			bool EncryptionRequired = false; //!< Phase 9 local/host policy requires encryption (configured, not active state).
			uint64_t BytesSent = 0;
			uint64_t BytesReceived = 0;
			uint64_t ReplayFinalHash = 0;
			// Phase 8 manifest/sync status.
			bool ModSyncActive = false;
			uint8_t ModSyncStateValue = 0;
			bool ModSyncRestartRequired = false;
			uint32_t ModSyncFilesCompleted = 0;
			uint32_t ModSyncFilesTotal = 0;
			uint64_t ModSyncBytesCompleted = 0;
			uint64_t ModSyncBytesTotal = 0;
		};

		using LocalInputProvider = std::function<void(uint32_t targetTick, int localSlot, PlayerInputFrame& outFrame)>;

		MultiplayerMan();
		~MultiplayerMan();

		/// Applies a parsed launch configuration (before Start). Normalizes/sanitizes the player name.
		/// @param config The launch configuration.
		void Configure(const NetLaunchConfig& config);

		/// Gets whether a direct-IP host/join session was requested.
		/// @return Whether networking is requested.
		bool IsNetRequested() const;

		/// Starts sockets/connection attempts (host listen or client join). Call after data modules are loaded.
		void Start();

		/// Registers the local input capture callback used once per lockstep tick for tick T+D.
		/// @param provider Callback; when unset, local hardware capture through UInputMan is used.
		void SetLocalInputProvider(LocalInputProvider provider);

		/// Polls network sockets, handshakes, control messages, UDP bundles and session timeouts.
		void Poll();

		/// Returns and clears the pending request to launch the configured network Activity.
		/// @param outActivityType Receives the Activity class name.
		/// @param outActivityName Receives the Activity preset name.
		/// @return Whether an Activity launch is pending.
		bool ConsumeStartActivityRequest(std::string& outActivityType, std::string& outActivityName);

		/// Gets whether the lockstep match is running (start barrier completed, not terminated).
		/// @return Whether the match is running.
		bool IsMatchRunning() const;

		/// Gets whether the ordered input bundle for the next simulation tick is ready to apply.
		/// @return Whether the next tick can run; never true while stalled, desynced or host lost.
		bool IsTickReady() const;

		/// Applies the ordered bundle for the next tick to UInputMan and captures/sends the local frame
		/// for tick T+D. Must be called once per executed simulation tick before the simulation body.
		/// @return Whether the tick began; false keeps the whole simulation body skipped.
		bool BeginSimTick();

		/// Completes the current simulation tick: computes/sends the 60-tick checksum and advances the tick.
		void OnSimTickCompleted();

		/// Gets a status snapshot.
		/// @return The status snapshot.
		Status GetStatus() const;

		/// Gets a palette-safe overlay/log message describing the current network state (empty when normal running).
		/// @return Human-readable status message.
		std::string GetOverlayMessage() const;

		/// Gets whether a fatal session error occurred (protocol error, host lost, join timeout, desync).
		/// @return Whether the session failed.
		bool HasFatalError() const;

		/// Gets whether the match ended due to desync pause.
		/// @return Whether a desync pause is active.
		bool IsDesyncPaused() const;

		/// Gets whether the client lost the host connection.
		/// @return Whether host loss was detected.
		bool IsHostLost() const;

		/// Gets the local human slot assigned by the host (0 for host, >=1 for clients).
		/// @return The local slot index.
		uint8_t GetLocalSlot() const;

		/// Gets whether roster data from the start config is available.
		/// @return Whether the roster is available.
		bool HasRoster() const;

		/// Copies the synchronized roster and slot counts for activity setup.
		/// @param outRoster Receives all slot entries (indexed by slot).
		/// @param outTotalSlots Receives the total active slot count.
		/// @param outLocalSlot Receives the local human slot.
		/// @return Whether roster data was available.
		bool GetRoster(std::array<NetRosterEntry, Players::MaxPlayerCount>& outRoster, uint8_t& outTotalSlots, uint8_t& outLocalSlot) const;

#pragma region Phase 6 Lobby API
		/// Starts hosting a Phase 6 lobby (binds sockets, initializes host roster; host slot 0).
		bool StartHostingLobby(const LobbyHostConfig& config);

		/// Starts joining a Phase 6 lobby by direct IP/port.
		bool StartJoiningLobby(const LobbyJoinConfig& config);

		/// Leaves the current lobby/session (host or client), closes sockets and releases locks. Does not mark a fatal error.
		void LeaveLobby();

		/// Aborts a pending/in-progress lobby start after an Activity launch failure: notifies established peers
		/// with LobbyError(StartFailed), resets start/match barrier state and leaves a visible Error state.
		/// In non-lobby (Phase 5) mode this marks a fatal session error.
		void AbortLobbyStart(const std::string& detail);

		/// Returns whether a lobby/session is currently active (Hosting/Joining/InLobby/Starting/InMatch).
		bool IsLobbyActive() const;

		/// Normalizes/sanitizes a lobby player name (control stripping, valid UTF-8, <=24 bytes, non-empty).
		static bool NormalizeLobbyPlayerName(std::string_view input, std::string& outValue);

		/// Starts LAN discovery browsing on the given host port (UDP broadcast + loopback, Android MulticastLock held).
		void StartDiscovery(uint16_t port);

		/// Stops LAN discovery browsing and releases the Android MulticastLock.
		void StopDiscovery();

		/// Returns the currently discovered LAN hosts (bounded, deduplicated).
		std::vector<DiscoveredHost> GetDiscoveredHosts() const;

		/// Clears the discovered hosts list.
		void ClearDiscoveredHosts();

		/// Gets the current lobby snapshot (host-authoritative roster and state).
		LobbySnapshot GetLobbySnapshot() const;

		/// Host: updates any lobby slot's authoritative fields (team/color/ready/spectator/name) with color collision resolution.
		bool HostUpdateLobbySlot(uint8_t slot, uint8_t team, uint8_t colorIndex, bool ready, bool spectator, const std::string& playerName);

		/// Host: converts a non-remote slot to/from AI (host slot 0 is rejected; connected remote humans are rejected).
		/// AI -> human conversion is unsupported in Phase 6: HostSetLobbySlotIsAI(slot, false) on an AI slot
		/// returns false and sets a visible LobbyFailure/detail instead of silently succeeding.
		bool HostSetLobbySlotIsAI(uint8_t slot, bool isAI);

		/// Host: selects the lobby activity/shape (network-compatible validation happens in the menu via PresetMan).
		bool SetLobbyScenario(const std::string& activityType, const std::string& activityName, const std::string& scenarioName);

		/// Host: requests the start handoff (StartConfig/StartReady/StartAck barrier) from the current lobby roster.
		bool StartMatchFromLobby();

		/// Local (host direct or client request): updates own lobby slot fields (all fields requested).
		bool RequestLobbyUpdate(bool ready, uint8_t team, uint8_t colorIndex, bool spectator, const std::string& playerName);

		/// Convenience: updates own ready flag using the current snapshot fields.
		bool SetLobbyReady(bool ready);

		/// Sends a chat message (scope 0 all, 1 team). Validates 240 UTF-8 bytes/control stripping and enforces local rate limit.
		bool SendChat(uint8_t scope, const std::string& text);

		/// Gets the bounded chat log.
		const std::vector<NetChatEntry>& GetChatLog() const;

		/// Gets a monotonically increasing chat revision for UI refresh checks.
		uint32_t GetChatRevision() const;

		/// Maps a typed failure reason to a short user-visible string.
		static const char* LobbyFailureReasonText(LobbyFailureReason reason);

		/// Phase 10 explicit risk-gate fallback (restart-only rejoin): stable visible reason text returned in
		/// typed HandshakeReject(ShuttingDown) details for late/mid-match joins. No snapshot/resync protocol
		/// exists in v1; the host restarts a fresh lobby/match instead.
		static const char* RejoinPolicyReasonText();

		/// Phase 10 risk-gate fallback: stable visible reason text for disabled spectators (lobby/UI detail).
		static const char* SpectatorPolicyReasonText();
#pragma endregion

#pragma region Phase 8 Mod Manifest & Verified Sync API
		/// Recomputes (or loads cached) the active-module manifest now. forceRecompute ignores the cache.
		void RefreshModManifest(bool forceRecompute = false);

		/// Gets the local active-module SHA-256 digest as 64 lowercase hex characters (empty before first computation).
		std::string GetLocalManifestDigestHex() const;

		/// Gets/sets whether this host offers explicit opt-in verified mod sync to mismatched clients.
		/// Applies to new handshakes/pending offers; existing established connections are unchanged.
		bool IsModSyncEnabled() const;
		void SetModSyncEnabled(bool enabled);

		/// Gets the current mod-sync UI snapshot (host offer status or client offer/transfer/progress/result).
		ModSyncSnapshot GetModSyncSnapshot() const;

		/// Client: accepts the pending host offer. Modules needing overwrite consent are declined unless
		/// allowOverwrite is true (per-module decisions can be set explicitly before calling Send/this).
		bool AcceptModSync(bool allowOverwrite = false);

		/// Client: explicitly declines the pending host offer (sends SyncDecline; no files are written).
		bool DeclineModSync();

		/// Client: sets one offered module's decision while the offer is pending. Overwrite-needed modules
		/// require overwriteConsent=true to be accepted.
		bool SetModSyncModuleDecision(const std::string& moduleName, bool accept, bool overwriteConsent);

		/// Human-readable name for a ModSyncState value.
		static const char* ModSyncStateName(ModSyncState state);
#pragma endregion

#pragma region Phase 7 Hardening API
		/// Host/client: requests a reliable tick-barriered match action (0 Pause, 1 Resume, 2 Surrender, 3 End).
		/// Host issues a MatchControlOrder directly; clients send a MatchControlRequest to the host.
		bool RequestMatchAction(MatchAction action);

		/// Convenience wrappers for host pause/resume/surrender/end requests.
		bool RequestHostPause() { return RequestMatchAction(MatchAction::Pause); }
		bool RequestHostResume() { return RequestMatchAction(MatchAction::Resume); }
		bool RequestSurrender() { return RequestMatchAction(MatchAction::Surrender); }
		bool RequestMatchEnd() { return RequestMatchAction(MatchAction::End); }

		/// Gets whether the match is currently paused by an applied MatchControlOrder.
		bool IsMatchPaused() const;

		/// Gets whether the match ended cleanly via a MatchControlOrder End (or replay completion).
		bool IsMatchEnded() const;

		/// Gets the mask of slots currently taken over by deterministic AI (CIM_AI) or NoInput (controller disabled).
		uint16_t GetAiControlledMask() const;

		/// Gets the mask of slots that surrendered.
		uint16_t GetSurrenderedMask() const;

		/// Host: starts recording the bounded/compressed input log for the next/current host match.
		bool StartInputLogRecording(const std::string& path);

		/// Stops input log recording and flushes the bounded end record.
		void StopInputLogRecording();

		/// Starts headless replay from an input log file (verifies checkpoints and final hash).
		/// @param path Input log path.
		/// @param outError Receives a visible error on failure.
		/// @return Whether replay started.
		bool StartReplay(const std::string& path, std::string& outError);

		/// Reads only the seed from an input log header (used before RNG/Lua initialization).
		static bool ReadInputLogSeed(const std::string& path, uint32_t& outSeed, std::string& outError);

		bool IsReplayActive() const;
		bool HasReplayMismatch() const;

		/// Gets whether replay reached its recorded EndRecord.FinalTick (hash verified or mismatch recorded).
		bool IsReplayFinished() const;

		/// Gets the last replay failure detail (empty when no replay failure occurred).
		std::string GetReplayError() const;
#pragma endregion

		/// Closes sockets/connections and resets session state (called from Main DestroyManagers).
		void Destroy();

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};

} // namespace RTE
