#pragma once

#include "ModManifest.h"
#include "Sha256.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace RTE {

	/// Phase 8 verified host->client mod/script sync boundary helpers (no GUI/transport dependencies).
	/// Host reads files only from active non-official module directories under Mods/; the client writes only
	/// into Mods/.staging/<session>/... and installs atomically into Mods/<module> after full verification.
	/// Official Data/ is never a target (see .context/NET-PROTOCOL.md Section 14 and DR-SEC-1).
	namespace ModSync {

		inline constexpr uint64_t c_MaxFileBytes = 64ULL * 1024ULL * 1024ULL; //!< Max syncable file size (64 MiB).
		inline constexpr uint64_t c_MaxTotalBytes = 256ULL * 1024ULL * 1024ULL; //!< Max total bytes per sync session.
		inline constexpr uint32_t c_MaxFiles = 4096; //!< Max total files per sync session.
		inline constexpr uint32_t c_MaxChunkBytes = 16384; //!< Max bytes per ChunkRequest/Chunk payload.
		inline constexpr size_t c_MaxPathBytes = 240; //!< Max module-relative path UTF-8 bytes.
		inline constexpr size_t c_MaxPathComponents = 16; //!< Max path components.
		inline constexpr size_t c_MaxModuleNameBytes = 64; //!< Max module name bytes.
		inline constexpr size_t c_MaxSyncModules = 16; //!< Max modules per SyncOffer/SyncAccept.
		inline constexpr uint64_t c_StaleStagingAgeSeconds = 3600; //!< Minimum age before startup/reset may sweep a Mods/.staging session directory.

		/// Identity of one applied/served sync chunk used for duplicate-retry tolerance.
		struct ChunkIdentity {
			uint32_t SessionId = 0;
			std::string ModuleName;
			std::string Path;
			uint64_t Offset = 0;
			uint32_t Length = 0;
			Sha256::Digest ChunkHash{};
		};

		/// Returns true when two chunk identities match (session/module/path/offset/length/hash).
		bool MatchesChunkIdentity(const ChunkIdentity& left, const ChunkIdentity& right);

		enum class PathStatus : uint8_t {
			Ok = 0,
			Empty,
			TooLong,
			TooManyComponents,
			Absolute,
			DriveLetter,
			Unc,
			Traversal,
			EmptyComponent,
			DotComponent,
			HiddenComponent,
			VolatilePath,
			ControlChar,
			InvalidChar,
			TrailingDotOrSpace,
			ReservedName,
			Backslash,
			InvalidModuleName,
			CaseCollision,
			Count
		};

		const char* PathStatusName(PathStatus status);

		/// Validates a sync module name: safe single component, <= 64 bytes, exact ".rte" suffix, not "."/"..".
		bool ValidateModuleName(std::string_view name, PathStatus& outStatus);

		/// Validates a canonical generic-slash module-relative path; rejects absolute/drive/UNC/traversal/
		/// dot components/control/Windows-invalid chars/empty components/trailing dot or space/reserved
		/// device names/too long/too many components.
		bool ValidateRelativePath(std::string_view path, PathStatus& outStatus);

		/// Returns true (and the colliding pair) when two paths in a set differ only by ASCII case.
		bool HasCaseInsensitiveCollision(const std::vector<std::string>& paths, std::string& outFirst, std::string& outSecond);

		/// Returns true when parent contains a child entry differing from name only by ASCII case.
		/// Fails closed (returns true) if the parent cannot be enumerated or the 4096-entry scan cap
		/// is reached before the directory ends (collision cannot be ruled out).
		bool HasCaseInsensitiveEntry(const std::string& parent, const std::string& name);

		/// Whether the name is one of the official Data modules (never a sync install target).
		bool IsOfficialModuleName(std::string_view name);

		/// Validates a chunk offset/length for a file of the given size.
		bool ValidateChunkRange(uint64_t fileSize, uint64_t offset, uint32_t length);

		bool VerifyChunkHash(std::span<const uint8_t> bytes, const Sha256::Digest& expectedHash);

		/// Computes SHA-256 of a file (bounded by maxBytes); rejects unreadable/oversized/changed files.
		bool ComputeFileHash(const std::string& filePath, uint64_t maxBytes, Sha256::Digest& outHash, uint64_t& outSize, std::string& outError);

		/// Detects symlinks/junctions/reparse points (and reports existence) without following them.
		bool IsSymlinkOrReparse(const std::string& path, bool& outExists);

		/// Walks/creates a directory tree below rootPath component-by-component, rejecting any existing
		/// symlink/reparse component or non-directory component. relativeDir uses generic '/' separators.
		bool EnsureSafeDirectoryTree(const std::string& rootPath, const std::string& relativeDir, std::string& outFullPath, std::string& outError);

		/// Paths under the user Mods root: Mods/.staging and Mods/.staging/<8-hex session>.
		std::string GetStagingRoot(const std::string& modsRoot);
		std::string GetSessionStagingDir(const std::string& modsRoot, uint32_t sessionId);
		/// Overwrite backups live outside the staging cleanup root: Mods/.backup/<8-hex session>.
		/// A failed restore deliberately retains the backup there (never deleted by session cleanup).
		std::string GetBackupRoot(const std::string& modsRoot);
		std::string GetSessionBackupDir(const std::string& modsRoot, uint32_t sessionId);
		bool PrepareStagingRoot(const std::string& modsRoot, std::string& outError);
		void CleanupSessionStaging(const std::string& modsRoot, uint32_t sessionId);
		/// Removes stale session staging directories under Mods/.staging that are older than
		/// minAgeSeconds (last_write_time), skipping activeSessionId's directory and never following
		/// symlinks/reparse points. Recent/active directories (including other running processes' staging)
		/// are preserved; stat/enumeration errors fail closed (skip the entry).
		void SweepStaleStaging(const std::string& modsRoot, size_t maxEntries = 32, uint64_t minAgeSeconds = c_StaleStagingAgeSeconds, uint32_t activeSessionId = 0);

		/// Host read: validates module/path and reads a bounded chunk from Mods/<module>/<path>; rejects
		/// symlinks, traversal, out-of-range offsets/lengths, and files over c_MaxFileBytes.
		bool ReadChunkFromModule(const std::string& modsRoot, const std::string& moduleName, const std::string& relPath, uint64_t offset, uint32_t length, std::vector<uint8_t>& outBytes, Sha256::Digest& outChunkHash, std::string& outError);

		enum class InstallResult : uint8_t {
			OkInstalled = 0,
			OkSameContent = 1,
			RequiresOverwriteConsent = 2,
			Failed = 3
		};

		/// Client-side staging/verification/install engine for one sync session. All writes go to
		/// Mods/.staging/<session>/<module>/... and install atomically into Mods/<module> only after
		/// every file and the module digest are verified. Official Data/ is never touched.
		class ClientStaging {

		public:
			ClientStaging();
			~ClientStaging();

			ClientStaging(const ClientStaging&) = delete;
			ClientStaging& operator=(const ClientStaging&) = delete;

			/// Begins a staging session. Always starts from a fresh empty Mods/.staging/<session>/:
			/// any pre-existing plain directory for that session is safely removed (symlinks/reparse fail closed).
			bool Begin(const std::string& modsRoot, uint32_t sessionId, std::string& outError);

			/// Prepares a module directory under the staging session.
			bool PrepareModule(const std::string& moduleName, std::string& outError);

			/// Registers one expected file (validated path/module, size, expected SHA-256, limits).
			bool PrepareFile(const std::string& moduleName, const std::string& relPath, uint64_t size, const Sha256::Digest& expectedHash, std::string& outError);

			/// Verifies one chunk (offset must be sequential, bounds, chunk SHA-256) and appends it to staging.
			bool ApplyChunk(const std::string& moduleName, const std::string& relPath, uint64_t offset, const uint8_t* data, size_t length, const Sha256::Digest& chunkHash, std::string& outError);

			/// Verifies the complete staged file SHA-256 and size.
			bool FinishFile(const std::string& moduleName, const std::string& relPath, std::string& outError);

			/// Re-scans the staged module directory (fail closed on symlinks/reparse points, extra or missing
			/// files, size/hash mismatch), verifies the offered module digest over all staged files, then
			/// atomically installs the module into Mods/<moduleName>. Requires overwriteConsent when a
			/// differing target already exists. Overwrite backup lives under Mods/.backup/<session>/ and is
			/// restored/retained (never deleted) if restore fails.
			/// Returns false only on failure/error; check outResult for RequiresOverwriteConsent/OkSameContent.
			bool FinalizeModule(const std::string& moduleName, const Sha256::Digest& expectedModuleDigest, bool overwriteConsent, InstallResult& outResult, std::string& outError);

			bool IsModulePrepared(const std::string& moduleName) const;
			bool IsFileComplete(const std::string& moduleName, const std::string& relPath) const;

			/// Removes the session staging directory and resets state (idempotent; called on all failure paths).
			void Cleanup();

			bool IsActive() const { return m_Active; }
			uint32_t GetSessionId() const { return m_SessionId; }
			uint32_t GetFilesCompleted() const { return m_FilesCompleted; }
			uint64_t GetBytesReceived() const { return m_BytesReceived; }
			const std::string& GetSessionDirectory() const { return m_SessionDirectory; }

		private:
			struct FileState {
				uint64_t Size = 0;
				uint64_t Received = 0;
				Sha256::Digest ExpectedHash{};
				std::unique_ptr<Sha256::Hasher> Hasher;
				std::string StagedPath;
				bool Complete = false;
			};

			struct ModuleState {
				bool Prepared = false;
				std::string StagedDirectory;
				std::map<std::string, FileState> Files;
			};

			std::string m_ModsRoot;
			std::string m_SessionRoot;
			std::string m_SessionDirectory;
			uint32_t m_SessionId = 0;
			uint32_t m_FilesCompleted = 0;
			uint32_t m_TotalFileCount = 0;
			uint64_t m_BytesReceived = 0;
			uint64_t m_TotalBytesDeclared = 0;
			bool m_Active = false;
			std::map<std::string, ModuleState> m_Modules;
		};

	} // namespace ModSync

} // namespace RTE
