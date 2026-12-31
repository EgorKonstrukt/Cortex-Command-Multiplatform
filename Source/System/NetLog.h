#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace RTE {

	/// Structured `key=value` network logger (`ts_ms`, `tick`, `event`, fields). Writes to stderr and an
	/// optional bounded/rotated file configured with `-net-log <path>`. Secrets/chat bodies are redacted.
	/// Single-thread invariant: all logging must happen on the main thread (no internal mutex); signal
	/// handlers must only set a flag and never call NetLog.
	class NetLog {

	public:
		static constexpr uint64_t c_MaxFileBytes = 4ULL * 1024ULL * 1024ULL;

		/// Gets the process-wide logger instance.
		/// @return The singleton logger.
		static NetLog& Instance();

		/// Configures optional file output (bounded/rotated) and stderr output.
		/// @param path File path; empty disables the file.
		/// @param enableStderr Whether to also mirror structured lines to stderr.
		/// @param maxFileBytes Rotation threshold in bytes (clamped to >= 256; default 4 MiB; test seam).
		void Configure(const std::string& path, bool enableStderr = true, uint64_t maxFileBytes = c_MaxFileBytes);

		/// Closes any open file.
		void Shutdown();

		/// Logs one structured event with pre-formatted `key=value` fields (sanitized, line-bounded).
		/// Raw values are routed through RedactValue so sensitive keys are never written verbatim.
		/// @param tick Simulation tick or 0 when not applicable.
		/// @param event Event name (e.g. handshake, state, checksum, pause).
		/// @param keyValues Space-separated key=value text. Never pass secrets or chat bodies.
		void Log(uint64_t tick, std::string_view event, std::string_view keyValues = std::string_view());

		/// Logs one structured event from typed key/value pairs with redaction of sensitive keys.
		/// @param tick Simulation tick or 0.
		/// @param event Event name.
		/// @param fields Ordered key/value pairs.
		void LogFields(uint64_t tick, std::string_view event, const std::vector<std::pair<std::string, std::string>>& fields);

		/// Returns whether file logging is currently active.
		bool IsFileEnabled() const { return m_File.is_open(); }

		/// Builds one bounded, sanitized, redacted structured line (pure/testable; no file I/O).
		/// @param tick Simulation tick or 0.
		/// @param event Event name.
		/// @param keyValues Space-separated key=value text.
		/// @param timestampMs Monotonic timestamp in ms.
		/// @return The formatted line, capped at c_NetLogMaxLineBytes.
		static std::string FormatLine(uint64_t tick, std::string_view event, std::string_view keyValues, uint64_t timestampMs);

		/// Redacts values for sensitive keys (password/secret/token/key/auth/chat) and sanitizes text.
		/// The non-secret status field `host_auth` (none|password|unauthenticated) is logged verbatim
		/// (sanitized) so operators can distinguish password-authenticated hosts from encryption-only ones.
		static std::string RedactValue(std::string_view key, std::string_view value);

		/// Strips control characters, collapses unsafe chars, and truncates to maxBytes.
		static std::string SanitizeValue(std::string_view value, size_t maxBytes = 96);

		/// Monotonic milliseconds since epoch (not simulation time).
		static uint64_t GetMonotonicMs();

	private:
		NetLog() = default;
		~NetLog();
		NetLog(const NetLog&) = delete;
		NetLog& operator=(const NetLog&) = delete;

		void WriteLine(const std::string& line);
		void OpenFile();
		void RotateFile();

		std::string m_Path;
		bool m_StderrEnabled = true;
		bool m_Configured = false;
		std::ofstream m_File;
		uint64_t m_FileBytes = 0;
		uint64_t m_MaxFileBytes = c_MaxFileBytes;
	};

} // namespace RTE
