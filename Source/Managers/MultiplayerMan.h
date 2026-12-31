#pragma once

#include "PlayerInputFrame.h"
#include "Singleton.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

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
	};

	/// Per-slot roster metadata exposed to NetGameActivity (no transport types).
	struct NetRosterEntry {
		uint8_t Slot = 0;
		bool Active = false;
		bool Human = false;
		bool Remote = false;
		uint8_t Team = 0;
		uint8_t ColorIndex = 0;
		std::string PlayerName;
	};

	/// Process-wide lockstep session manager. Owns host/client session state, tick scheduling, host-ordered
	/// input bundle exchange over UDP, TCP start/checksum control messages, stall/desync/host-loss detection
	/// and status reporting. Has no GUI dependencies; transport types stay private in the .cpp.
	class MultiplayerMan : public Singleton<MultiplayerMan> {

	public:
		enum class Mode : uint8_t {
			Offline = 0,
			Host = 1,
			Client = 2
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

		/// Closes sockets/connections and resets session state (called from Main DestroyManagers).
		void Destroy();

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};

} // namespace RTE
