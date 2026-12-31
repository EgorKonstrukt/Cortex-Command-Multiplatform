#pragma once

#include "Sha256.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace RTE {

	/// Phase 8 active-module SHA-256 content manifest (see .context/NET-PROTOCOL.md Section 14).
	/// Active modules = loaded official Data modules + enabled mods/global-script modules under Mods/
	/// (loaded or present-and-enabled on disk). Generated userdata save modules are excluded.
	/// Pure canonicalization/digest/diff helpers require no Data and are exercised by -netselftest.
	namespace ModManifest {

		inline constexpr uint32_t c_ManifestVersion = 1;
		inline constexpr size_t c_MaxModuleNameBytes = 64;
		inline constexpr size_t c_MaxRelativePathBytes = 512; //!< Manifest path cap (sync transfers use the tighter 240-byte/16-component ModSync cap).
		inline constexpr size_t c_MaxPathComponents = 32;
		inline constexpr size_t c_MaxModules = 256;
		inline constexpr size_t c_MaxFilesPerModule = 65536;
		inline constexpr size_t c_MaxCacheFileBytes = 64ULL * 1024ULL * 1024ULL;

		enum class ModuleKind : uint8_t {
			Official = 0, //!< Official Data/<name>.rte module (never writable by sync).
			User = 1 //!< User/mod/global-script module under Mods/<name>.rte.
		};

		struct FileRecord {
			std::string Path; //!< Module-relative canonical generic-slash path (sorted byte order).
			uint64_t Size = 0;
			Sha256::Digest Hash{};
			int64_t Mtime = 0; //!< Cache invalidation metadata only; never part of any digest.
		};

		struct ModuleRecord {
			std::string Name; //!< Module file name, e.g. "Base.rte".
			ModuleKind Kind = ModuleKind::Official;
			std::string RootRelativePath; //!< "Data/<name>" or "Mods/<name>" (not part of the digest).
			uint64_t TotalBytes = 0; //!< Sum of file sizes.
			Sha256::Digest Digest{}; //!< SHA-256 over the canonical module record.
			std::vector<FileRecord> Files; //!< Sorted by Path.
		};

		struct ModuleSummary {
			std::string Name;
			ModuleKind Kind = ModuleKind::Official;
			Sha256::Digest Digest{};
			uint32_t FileCount = 0;
			uint64_t TotalBytes = 0;
		};

		struct Manifest {
			uint32_t Version = c_ManifestVersion;
			Sha256::Digest Digest{};
			std::vector<ModuleRecord> Modules; //!< Canonical order: Name byte order, then Kind.
		};

		struct ModuleSource {
			std::string Name;
			ModuleKind Kind = ModuleKind::Official;
			std::string RootPath; //!< Absolute path on disk (cwd-prefixed).
			std::string RelativeRoot; //!< "Data/<name>" or "Mods/<name>".
		};

		/// Canonicalizes module file order and recomputes TotalBytes/Digest. RootRelativePath is left as-is.
		void CanonicalizeModule(ModuleRecord& module);

		/// Sorts modules canonically (Name, then Kind), canonicalizes each module, and recomputes Digest.
		void CanonicalizeManifest(Manifest& manifest);

		/// SHA-256 over the canonical module record bytes (see NET-PROTOCOL.md Section 14.1).
		Sha256::Digest ComputeModuleDigest(const ModuleRecord& module);

		/// SHA-256 over the canonical sorted module records (see NET-PROTOCOL.md Section 14.1).
		Sha256::Digest ComputeManifestDigest(const std::vector<ModuleRecord>& modules);

		/// Returns whether a module-relative path is a volatile/excluded file (hidden, *.log, OS junk, !NEW).
		/// Shared with ModSync path validation so sync never accepts paths excluded from manifests.
		bool IsVolatilePath(std::string_view relativePath);

		/// Returns whether a name is a safe single-component module name (<= 64 bytes, no separators/control,
		/// portable on Windows/Linux/Android, not a reserved device name, valid UTF-8 without C1 controls).
		bool IsSafeModuleName(std::string_view name);

		/// Shared canonical list of official Data module names (case-insensitive lookup).
		/// Used by PresetMan and ModSync so both agree on which modules are official/never writable.
		const std::vector<std::string_view>& OfficialModuleNames();
		bool IsOfficialModuleName(std::string_view name);

		/// Summaries for the ManifestResponse wire message (canonical order, bounded later by caller).
		std::vector<ModuleSummary> Summarize(const Manifest& manifest);

		/// Finds a module by name/kind; returns nullptr when absent.
		const ModuleRecord* FindModule(const Manifest& manifest, std::string_view name, ModuleKind kind);

		/// Module/file-level diff summary for mismatch UI. "local" is the viewing peer, "remote" the other side;
		/// Added* means present only in remote (would be installed by sync), Removed* only in local.
		struct DiffSummary {
			uint32_t ModulesAdded = 0;
			uint32_t ModulesRemoved = 0;
			uint32_t ModulesChanged = 0;
			uint32_t FilesAdded = 0;
			uint32_t FilesRemoved = 0;
			uint32_t FilesChanged = 0;
			uint32_t FilesResized = 0;
			std::vector<std::string> AddedModules;
			std::vector<std::string> RemovedModules;
			std::vector<std::string> ChangedModules;
			std::vector<std::string> AddedFiles;
			std::vector<std::string> RemovedFiles;
			std::vector<std::string> ChangedFiles;
			std::vector<std::string> ResizedFiles;

			bool Identical() const {
				return ModulesAdded == 0 && ModulesRemoved == 0 && ModulesChanged == 0 && FilesAdded == 0 && FilesRemoved == 0 && FilesChanged == 0 && FilesResized == 0;
			}
			/// Bounded multi-line summary for UI/logs (never includes file contents).
			std::string Format(size_t maxLines = 12) const;
		};

		DiffSummary Diff(const Manifest& local, const Manifest& remote);

		/// Enumerates active module sources (loaded official modules + loaded/present enabled non-userdata mods).
		/// Requires PresetMan/SettingsMan/System to be initialized (after data module load).
		bool EnumerateActiveModuleSources(std::vector<ModuleSource>& outSources, std::string& outError);

		/// Scans one module directory (no symlink following, volatile files excluded, sorted paths, streaming
		/// SHA-256 per file). Fails closed on unreadable/oversized paths or file-count limits.
		bool ScanModuleSource(const ModuleSource& source, ModuleRecord& outRecord, std::string& outError);

		/// Scans an arbitrary module directory root (used for sync staging/install verification).
		bool ScanModuleDirectory(const std::string& rootPath, const std::string& moduleName, ModuleKind kind, const std::string& relativeRoot, ModuleRecord& outRecord, std::string& outError);

		/// Returns the per-user manifest cache path (Userdata/modmanifest.cache).
		std::string GetCachePath();

		/// Loads/saves the manifest cache (atomic temp+rename write; corrupt/partial files are ignored).
		bool LoadCache(const std::string& cachePath, std::vector<ModuleRecord>& outModules, std::string& outError);
		bool SaveCache(const std::string& cachePath, const std::vector<ModuleRecord>& modules, std::string& outError);

		/// Computes the active manifest, reusing cached per-module hashes when the enumerated module set and
		/// per-file metadata (path/size/mtime) are unchanged. forceRecompute ignores the cache. Always requires
		/// initialized managers; deterministic across Windows/Linux/Android (paths normalized, bytes hashed).
		bool ComputeActiveManifest(Manifest& outManifest, std::string& outError, bool forceRecompute = false);

		/// Pure helper: builds a manifest object from already-scanned module records (used by tests/sync).
		Manifest BuildManifest(std::vector<ModuleRecord> modules);

	} // namespace ModManifest

} // namespace RTE
