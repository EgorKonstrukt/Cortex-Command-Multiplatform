#include "ModSync.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "Windows.h"
#endif

namespace RTE {

	namespace ModSync {

		namespace {

			namespace fs = std::filesystem;

			std::string ToLowerAscii(std::string_view input) {
				std::string result(input);
				std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) { return static_cast<char>(character >= 'A' && character <= 'Z' ? character - 'A' + 'a' : character); });
				return result;
			}

			bool EqualsIgnoreCase(std::string_view left, std::string_view right) {
				if (left.size() != right.size()) {
					return false;
				}
				for (size_t index = 0; index < left.size(); ++index) {
					unsigned char a = static_cast<unsigned char>(left[index]);
					unsigned char b = static_cast<unsigned char>(right[index]);
					if (a >= 'A' && a <= 'Z') {
						a = static_cast<unsigned char>(a - 'A' + 'a');
					}
					if (b >= 'A' && b <= 'Z') {
						b = static_cast<unsigned char>(b - 'A' + 'a');
					}
					if (a != b) {
						return false;
					}
				}
				return true;
			}

			std::string JoinPath(const std::string& root, const std::string& relative) {
				if (relative.empty()) {
					return root;
				}
				if (root.empty()) {
					return relative;
				}
				if (root.back() == '/' || root.back() == '\\') {
					return root + relative;
				}
				return root + "/" + relative;
			}

			std::string MakeGenericRelative(const std::string& root, const fs::path& filePath) {
				std::string relative = filePath.lexically_relative(fs::path(root)).generic_string();
				std::replace(relative.begin(), relative.end(), '\\', '/');
				while (!relative.empty() && relative.front() == '/') {
					relative.erase(relative.begin());
				}
				return relative;
			}

			std::string Hex8(uint32_t value) {
				static constexpr char c_HexDigits[] = "0123456789abcdef";
				std::string text(8, '0');
				for (int index = 7; index >= 0; --index) {
					text[static_cast<size_t>(index)] = c_HexDigits[value & 0x0FU];
					value >>= 4;
				}
				return text;
			}

			bool IsDeviceReservedName(std::string_view component) {
				std::string base = ToLowerAscii(component);
				const size_t dot = base.find('.');
				if (dot != std::string::npos) {
					base.resize(dot);
				}
				if (base == "con" || base == "prn" || base == "aux" || base == "nul" || base == "conin$" || base == "conout$") {
					return true;
				}
				if (base.size() == 4 && (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0) && base[3] >= '0' && base[3] <= '9') {
					return true;
				}
				return false;
			}

			/// Rejects invalid UTF-8 and ASCII/C1 control characters (C0 0x00-0x1F, DEL 0x7F, C1 U+0080-U+009F).
			bool HasControlOrInvalidUtf8(std::string_view text) {
				size_t index = 0;
				while (index < text.size()) {
					const unsigned char lead = static_cast<unsigned char>(text[index++]);
					if (lead < 0x80) {
						if (lead < 0x20 || lead == 0x7F) {
							return true;
						}
						continue;
					}
					uint32_t codepoint = 0;
					size_t continuation = 0;
					if ((lead & 0xE0U) == 0xC0U) {
						codepoint = lead & 0x1FU;
						continuation = 1;
						if (codepoint < 2) {
							return true;
						}
					} else if ((lead & 0xF0U) == 0xE0U) {
						codepoint = lead & 0x0FU;
						continuation = 2;
					} else if ((lead & 0xF8U) == 0xF0U) {
						codepoint = lead & 0x07U;
						continuation = 3;
						if (codepoint > 4) {
							return true;
						}
					} else {
						return true;
					}
					if (index + continuation > text.size()) {
						return true;
					}
					for (size_t extra = 0; extra < continuation; ++extra) {
						const unsigned char next = static_cast<unsigned char>(text[index++]);
						if ((next & 0xC0U) != 0x80U) {
							return true;
						}
						codepoint = (codepoint << 6) | (next & 0x3FU);
					}
					if ((continuation == 2 && codepoint < 0x800U) || (continuation == 3 && codepoint < 0x10000U) || codepoint > 0x10FFFFU || (codepoint >= 0xD800U && codepoint <= 0xDFFFU)) {
						return true;
					}
					if (codepoint >= 0x80U && codepoint <= 0x9FU) {
						return true;
					}
				}
				return false;
			}

			PathStatus ValidateSingleComponent(std::string_view component) {
				if (component.empty()) {
					return PathStatus::EmptyComponent;
				}
				if (component == ".") {
					return PathStatus::DotComponent;
				}
				if (component == "..") {
					return PathStatus::Traversal;
				}
				if (component.front() == '.') {
					return PathStatus::HiddenComponent;
				}
				if (HasControlOrInvalidUtf8(component)) {
					return PathStatus::ControlChar;
				}
				for (const char character: component) {
					if (character == '\\') {
						return PathStatus::Backslash;
					}
					if (character == '/' || character == ':' || character == '*' || character == '?' || character == '"' || character == '<' || character == '>' || character == '|') {
						return PathStatus::InvalidChar;
					}
				}
				if (component.back() == '.' || component.back() == ' ') {
					return PathStatus::TrailingDotOrSpace;
				}
				if (IsDeviceReservedName(component)) {
					return PathStatus::ReservedName;
				}
				return PathStatus::Ok;
			}

			/// Safely removes a directory tree: refuses symlinks/reparse points anywhere (fail closed).
			bool RemoveTreeSafely(const std::string& path, std::string& outError) {
				std::error_code ec;
				bool exists = false;
				if (IsSymlinkOrReparse(path, exists)) {
					outError = "refusing to remove symlink/reparse path";
					return false;
				}
				if (!exists) {
					return true;
				}
				const fs::file_status rootStatus = fs::symlink_status(fs::path(path), ec);
				if (ec || fs::is_symlink(rootStatus) || !fs::is_directory(rootStatus)) {
					outError = "path is not a plain directory";
					return false;
				}
				std::vector<fs::path> directories;
				directories.push_back(fs::path(path));
				for (size_t index = 0; index < directories.size(); ++index) {
					fs::directory_iterator iterator(directories[index], ec);
					if (ec) {
						outError = "cannot enumerate directory for cleanup: " + ec.message();
						return false;
					}
					const fs::directory_iterator endIterator;
					while (iterator != endIterator) {
						const fs::directory_entry entry = *iterator;
						iterator.increment(ec);
						if (ec) {
							outError = "cannot enumerate directory for cleanup: " + ec.message();
							return false;
						}
						bool entryExists = false;
						if (IsSymlinkOrReparse(entry.path().generic_string(), entryExists)) {
							outError = "refusing to remove symlink/reparse entry during cleanup";
							return false;
						}
						const fs::file_status status = fs::symlink_status(entry.path(), ec);
						if (ec || fs::is_symlink(status)) {
							outError = "cannot stat entry during cleanup";
							return false;
						}
						if (fs::is_directory(status)) {
							directories.push_back(entry.path());
						}
					}
				}
				for (auto it = directories.rbegin(); it != directories.rend(); ++it) {
					fs::remove_all(*it, ec);
					if (ec) {
						outError = "cannot remove staged directory: " + ec.message();
						return false;
					}
				}
				return true;
			}

			/// Removes a backup entry whether it is a directory tree or a regular file (never follows links).
			bool RemoveBackupPathSafely(const std::string& path, std::string& outError) {
				std::error_code ec;
				bool exists = false;
				if (IsSymlinkOrReparse(path, exists)) {
					outError = "refusing to remove symlink/reparse backup path";
					return false;
				}
				if (!exists) {
					return true;
				}
				const fs::file_status status = fs::symlink_status(fs::path(path), ec);
				if (ec || fs::is_symlink(status)) {
					outError = "cannot stat backup path";
					return false;
				}
				if (fs::is_directory(status)) {
					return RemoveTreeSafely(path, outError);
				}
				if (!fs::is_regular_file(status)) {
					outError = "backup path is not a regular file or directory";
					return false;
				}
				fs::remove(fs::path(path), ec);
				if (ec) {
					outError = "cannot remove backup file: " + ec.message();
					return false;
				}
				return true;
			}

			bool HasCaseInsensitiveChild(const std::string& parent, const std::string& name, std::string& outExisting) {
				std::error_code ec;
				const fs::path parentPath(parent);
				const fs::file_status parentStatus = fs::status(parentPath, ec);
				if (ec) {
					if (ec == std::errc::no_such_file_or_directory) {
						return false; // Missing parent has no child entries.
					}
					return true; // Fail closed on parent stat/permission errors.
				}
				if (!fs::is_directory(parentStatus)) {
					return false;
				}
				fs::directory_iterator iterator(parentPath, ec);
				if (ec) {
					return true; // Fail closed on unreadable parent.
				}
				const fs::directory_iterator endIterator;
				size_t scanned = 0;
				while (iterator != endIterator && scanned < 4096) {
					const fs::directory_entry entry = *iterator;
					iterator.increment(ec);
					if (ec) {
						return true;
					}
					++scanned;
					const std::string entryName = entry.path().filename().string();
					if (entryName != name && EqualsIgnoreCase(entryName, name)) {
						outExisting = entryName;
						return true;
					}
				}
				if (iterator != endIterator) {
					return true; // Fail closed: the 4096-entry scan cap stopped enumeration before the end.
				}
				return false;
			}

		} // namespace

		const char* PathStatusName(PathStatus status) {
			switch (status) {
				case PathStatus::Ok:
					return "Ok";
				case PathStatus::Empty:
					return "Empty";
				case PathStatus::TooLong:
					return "TooLong";
				case PathStatus::TooManyComponents:
					return "TooManyComponents";
				case PathStatus::Absolute:
					return "Absolute";
				case PathStatus::DriveLetter:
					return "DriveLetter";
				case PathStatus::Unc:
					return "Unc";
				case PathStatus::Traversal:
					return "Traversal";
				case PathStatus::EmptyComponent:
					return "EmptyComponent";
				case PathStatus::DotComponent:
					return "DotComponent";
				case PathStatus::HiddenComponent:
					return "HiddenComponent";
				case PathStatus::VolatilePath:
					return "VolatilePath";
				case PathStatus::ControlChar:
					return "ControlChar";
				case PathStatus::InvalidChar:
					return "InvalidChar";
				case PathStatus::TrailingDotOrSpace:
					return "TrailingDotOrSpace";
				case PathStatus::ReservedName:
					return "ReservedName";
				case PathStatus::Backslash:
					return "Backslash";
				case PathStatus::InvalidModuleName:
					return "InvalidModuleName";
				case PathStatus::CaseCollision:
					return "CaseCollision";
				default:
					return "Unknown";
			}
		}

		bool IsOfficialModuleName(std::string_view name) {
			return ModManifest::IsOfficialModuleName(name);
		}

		bool ValidateModuleName(std::string_view name, PathStatus& outStatus) {
			outStatus = PathStatus::Ok;
			if (name.empty()) {
				outStatus = PathStatus::Empty;
				return false;
			}
			if (name.size() > c_MaxModuleNameBytes) {
				outStatus = PathStatus::TooLong;
				return false;
			}
			if (name == "." || name == "..") {
				outStatus = PathStatus::InvalidModuleName;
				return false;
			}
			if (name.front() == '.') {
				outStatus = PathStatus::HiddenComponent;
				return false;
			}
			if (HasControlOrInvalidUtf8(name)) {
				outStatus = PathStatus::ControlChar;
				return false;
			}
			for (const char character: name) {
				if (character == '/' || character == '\\') {
					outStatus = PathStatus::InvalidModuleName;
					return false;
				}
				if (character == ':' || character == '*' || character == '?' || character == '"' || character == '<' || character == '>' || character == '|') {
					outStatus = PathStatus::InvalidChar;
					return false;
				}
			}
			if (name.back() == '.' || name.back() == ' ') {
				outStatus = PathStatus::TrailingDotOrSpace;
				return false;
			}
			if (name.size() <= 4 || name.compare(name.size() - 4, 4, ".rte") != 0) {
				outStatus = PathStatus::InvalidModuleName;
				return false;
			}
			if (IsDeviceReservedName(name)) {
				outStatus = PathStatus::ReservedName;
				return false;
			}
			if (ModManifest::IsVolatilePath(name)) {
				outStatus = PathStatus::VolatilePath;
				return false;
			}
			return true;
		}

		bool ValidateRelativePath(std::string_view path, PathStatus& outStatus) {
			outStatus = PathStatus::Ok;
			if (path.empty()) {
				outStatus = PathStatus::Empty;
				return false;
			}
			if (path.size() > c_MaxPathBytes) {
				outStatus = PathStatus::TooLong;
				return false;
			}
			if (path.front() == '/' || path.front() == '\\') {
				outStatus = (path.size() >= 2 && (path[0] == '/' || path[0] == '\\') && (path[1] == '/' || path[1] == '\\')) ? PathStatus::Unc : PathStatus::Absolute;
				return false;
			}
			if (path.size() >= 2 && path[1] == ':' && ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'))) {
				outStatus = PathStatus::DriveLetter;
				return false;
			}
			size_t components = 0;
			size_t start = 0;
			while (start <= path.size()) {
				const size_t slash = path.find('/', start);
				const std::string_view component = slash == std::string_view::npos ? path.substr(start) : path.substr(start, slash - start);
				++components;
				if (components > c_MaxPathComponents) {
					outStatus = PathStatus::TooManyComponents;
					return false;
				}
				const PathStatus componentStatus = ValidateSingleComponent(component);
				if (componentStatus != PathStatus::Ok) {
					outStatus = componentStatus;
					return false;
				}
				if (slash == std::string_view::npos) {
					break;
				}
				start = slash + 1;
			}
			if (ModManifest::IsVolatilePath(path)) {
				outStatus = PathStatus::VolatilePath;
				return false;
			}
			return true;
		}

		bool HasCaseInsensitiveEntry(const std::string& parent, const std::string& name) {
			std::string existing;
			return HasCaseInsensitiveChild(parent, name, existing);
		}

		bool MatchesChunkIdentity(const ChunkIdentity& left, const ChunkIdentity& right) {
			return left.SessionId == right.SessionId && left.Offset == right.Offset && left.Length == right.Length && left.ModuleName == right.ModuleName && left.Path == right.Path && left.ChunkHash == right.ChunkHash;
		}

		bool HasCaseInsensitiveCollision(const std::vector<std::string>& paths, std::string& outFirst, std::string& outSecond) {
			std::set<std::string> seen;
			for (const std::string& path: paths) {
				const std::string lowered = ToLowerAscii(path);
				if (!seen.insert(lowered).second) {
					outFirst = path;
					outSecond = path;
					return true;
				}
			}
			return false;
		}

		bool ValidateChunkRange(uint64_t fileSize, uint64_t offset, uint32_t length) {
			if (fileSize > c_MaxFileBytes || length == 0 || length > c_MaxChunkBytes) {
				return false;
			}
			if (offset >= fileSize) {
				return false;
			}
			return static_cast<uint64_t>(length) <= fileSize - offset;
		}

		bool VerifyChunkHash(std::span<const uint8_t> bytes, const Sha256::Digest& expectedHash) {
			const Sha256::Digest actual = Sha256::HashBytes(bytes);
			return Sha256::Equal(actual, expectedHash);
		}

		bool ComputeFileHash(const std::string& filePath, uint64_t maxBytes, Sha256::Digest& outHash, uint64_t& outSize, std::string& outError) {
			outError.clear();
			std::error_code ec;
			const uintmax_t fileSize = fs::file_size(fs::path(filePath), ec);
			if (ec) {
				outError = "cannot stat file: " + filePath;
				return false;
			}
			if (fileSize > maxBytes) {
				outError = "file exceeds size limit: " + filePath;
				return false;
			}
			std::ifstream file(filePath, std::ios::binary);
			if (!file) {
				outError = "cannot open file: " + filePath;
				return false;
			}
			if (fileSize == 0) {
				outSize = 0;
				outHash = Sha256::HashBytes(std::span<const uint8_t>());
				return true;
			}
			Sha256::Hasher hasher;
			std::array<char, 65536> buffer{};
			uint64_t total = 0;
			for (;;) {
				file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
				const std::streamsize got = file.gcount();
				if (got > 0) {
					total += static_cast<uint64_t>(got);
					if (total > maxBytes) {
						outError = "file exceeds size limit while reading: " + filePath;
						return false;
					}
					hasher.Update(reinterpret_cast<const uint8_t*>(buffer.data()), static_cast<size_t>(got));
				}
				if (!file) {
					break;
				}
			}
			if (!file.eof()) {
				outError = "file read error: " + filePath;
				return false;
			}
			outSize = total;
			outHash = hasher.Final();
			return true;
		}

		bool IsSymlinkOrReparse(const std::string& path, bool& outExists) {
			outExists = false;
			if (path.empty()) {
				return false;
			}
			std::error_code ec;
			const fs::file_status status = fs::symlink_status(fs::path(path), ec);
			if (ec) {
				if (ec == std::errc::no_such_file_or_directory) {
					return false;
				}
				return true; // Fail closed on unexpected stat errors.
			}
			if (!fs::exists(status)) {
				return false;
			}
			outExists = true;
			if (fs::is_symlink(status)) {
				return true;
			}
#ifdef _WIN32
			const DWORD attributes = GetFileAttributesW(fs::path(path).c_str());
			if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
				return true;
			}
#endif
			return false;
		}

		bool EnsureSafeDirectoryTree(const std::string& rootPath, const std::string& relativeDir, std::string& outFullPath, std::string& outError) {
			outError.clear();
			outFullPath.clear();
			if (rootPath.empty()) {
				outError = "empty root path";
				return false;
			}
			bool exists = false;
			if (IsSymlinkOrReparse(rootPath, exists)) {
				outError = "root path is a symlink/reparse point";
				return false;
			}
			if (!exists) {
				std::error_code ec;
				fs::create_directories(fs::path(rootPath), ec);
				if (ec && !fs::is_directory(fs::path(rootPath))) {
					outError = "cannot create root directory: " + ec.message();
					return false;
				}
			}
			if (!fs::is_directory(fs::path(rootPath))) {
				outError = "root path is not a directory";
				return false;
			}
			fs::path current(rootPath);
			if (!relativeDir.empty()) {
				if (relativeDir.size() > c_MaxPathBytes + 64) {
					outError = "relative directory path too long";
					return false;
				}
				size_t start = 0;
				while (start <= relativeDir.size()) {
					const size_t slash = relativeDir.find('/', start);
					const std::string component = slash == std::string::npos ? relativeDir.substr(start) : relativeDir.substr(start, slash - start);
					if (component.empty() || component == "." || component == ".." || component.find('\\') != std::string::npos || component.find(':') != std::string::npos) {
						outError = "unsafe relative directory component";
						return false;
					}
					for (const char character: component) {
						const unsigned char byte = static_cast<unsigned char>(character);
						if (byte < 0x20 || byte == 0x7F) {
							outError = "control character in relative directory";
							return false;
						}
					}
					current /= fs::path(component);
					bool childExists = false;
					if (IsSymlinkOrReparse(current.generic_string(), childExists)) {
						outError = "symlink/reparse point in path component";
						return false;
					}
					if (childExists) {
						if (!fs::is_directory(current)) {
							outError = "path component is not a directory";
							return false;
						}
					} else {
						std::error_code ec;
						fs::create_directory(current, ec);
						if (ec && !fs::is_directory(current)) {
							outError = "cannot create directory component: " + ec.message();
							return false;
						}
					}
					if (slash == std::string::npos) {
						break;
					}
					start = slash + 1;
				}
			}
			outFullPath = current.generic_string();
			return true;
		}

		std::string GetStagingRoot(const std::string& modsRoot) {
			return JoinPath(modsRoot, ".staging");
		}

		std::string GetSessionStagingDir(const std::string& modsRoot, uint32_t sessionId) {
			return JoinPath(GetStagingRoot(modsRoot), Hex8(sessionId));
		}

		std::string GetBackupRoot(const std::string& modsRoot) {
			return JoinPath(modsRoot, ".backup");
		}

		std::string GetSessionBackupDir(const std::string& modsRoot, uint32_t sessionId) {
			return JoinPath(GetBackupRoot(modsRoot), Hex8(sessionId));
		}

		bool PrepareStagingRoot(const std::string& modsRoot, std::string& outError) {
			outError.clear();
			if (modsRoot.empty()) {
				outError = "empty mods root";
				return false;
			}
			bool exists = false;
			if (IsSymlinkOrReparse(modsRoot, exists)) {
				outError = "mods root is a symlink/reparse point";
				return false;
			}
			if (!exists) {
				std::error_code ec;
				fs::create_directory(fs::path(modsRoot), ec);
				if (ec && !fs::is_directory(fs::path(modsRoot))) {
					outError = "cannot create mods root: " + ec.message();
					return false;
				}
			}
			if (!fs::is_directory(fs::path(modsRoot))) {
				outError = "mods root is not a directory";
				return false;
			}
			const std::string stagingRoot = GetStagingRoot(modsRoot);
			if (IsSymlinkOrReparse(stagingRoot, exists)) {
				outError = "staging root is a symlink/reparse point";
				return false;
			}
			if (!exists) {
				std::error_code ec;
				fs::create_directory(fs::path(stagingRoot), ec);
				if (ec && !fs::is_directory(fs::path(stagingRoot))) {
					outError = "cannot create staging root: " + ec.message();
					return false;
				}
			}
			if (!fs::is_directory(fs::path(stagingRoot))) {
				outError = "staging root is not a directory";
				return false;
			}
			return true;
		}

		void CleanupSessionStaging(const std::string& modsRoot, uint32_t sessionId) {
			if (modsRoot.empty() || sessionId == 0) {
				return;
			}
			const std::string stagingRoot = GetStagingRoot(modsRoot);
			bool exists = false;
			if (IsSymlinkOrReparse(stagingRoot, exists) || !exists) {
				return;
			}
			std::string cleanupError;
			const std::string sessionDir = GetSessionStagingDir(modsRoot, sessionId);
			if (!RemoveTreeSafely(sessionDir, cleanupError)) {
				return; // Fail closed: never delete through a symlink/reparse tree.
			}
			// Remove the empty backup session directory (non-empty retained backups are deliberately kept).
			const std::string backupRoot = GetBackupRoot(modsRoot);
			bool backupExists = false;
			if (!IsSymlinkOrReparse(backupRoot, backupExists) && backupExists) {
				std::error_code removeBackupError;
				fs::remove(fs::path(GetSessionBackupDir(modsRoot, sessionId)), removeBackupError); // Empty only.
				fs::remove(fs::path(backupRoot), removeBackupError); // Empty only.
			}
			std::error_code removeError;
			fs::remove(fs::path(stagingRoot), removeError); // Removes only when empty.
		}

		void SweepStaleStaging(const std::string& modsRoot, size_t maxEntries, uint64_t minAgeSeconds, uint32_t activeSessionId) {
			if (modsRoot.empty() || maxEntries == 0) {
				return;
			}
			const std::string stagingRoot = GetStagingRoot(modsRoot);
			bool exists = false;
			if (IsSymlinkOrReparse(stagingRoot, exists) || !exists) {
				return;
			}
			const std::string activeName = activeSessionId != 0 ? Hex8(activeSessionId) : std::string();
			std::error_code ec;
			fs::directory_iterator iterator(fs::path(stagingRoot), ec);
			if (ec) {
				return;
			}
			const fs::directory_iterator endIterator;
			size_t processed = 0;
			while (iterator != endIterator && processed < maxEntries) {
				const fs::directory_entry entry = *iterator;
				iterator.increment(ec);
				if (ec) {
					return;
				}
				const fs::file_status status = entry.symlink_status(ec);
				if (ec || !fs::is_directory(status)) {
					ec.clear();
					continue;
				}
				if (!activeName.empty() && entry.path().filename().generic_string() == activeName) {
					continue;
				}
				++processed;
				bool entryIsReparse = false;
				if (IsSymlinkOrReparse(entry.path().generic_string(), entryIsReparse)) {
					continue;
				}
				std::error_code timeError;
				const fs::file_time_type lastWrite = entry.last_write_time(timeError);
				if (timeError) {
					continue; // Fail closed: unknown age is preserved.
				}
				const fs::file_time_type now = fs::file_time_type::clock::now();
				if (lastWrite >= now) {
					continue;
				}
				const auto ageSeconds = std::chrono::duration_cast<std::chrono::seconds>(now - lastWrite).count();
				if (ageSeconds < static_cast<long long>(minAgeSeconds)) {
					continue; // Recent/possibly active session from this or another process.
				}
				std::string cleanupError;
				RemoveTreeSafely(entry.path().generic_string(), cleanupError);
			}
		}

		bool ReadChunkFromModule(const std::string& modsRoot, const std::string& moduleName, const std::string& relPath, uint64_t offset, uint32_t length, std::vector<uint8_t>& outBytes, Sha256::Digest& outChunkHash, std::string& outError) {
			outBytes.clear();
			outError.clear();
			PathStatus moduleStatus = PathStatus::Ok;
			if (!ValidateModuleName(moduleName, moduleStatus)) {
				outError = std::string("invalid module name: ") + PathStatusName(moduleStatus);
				return false;
			}
			if (IsOfficialModuleName(moduleName)) {
				outError = "official modules are never served for sync";
				return false;
			}
			PathStatus pathStatus = PathStatus::Ok;
			if (!ValidateRelativePath(relPath, pathStatus)) {
				outError = std::string("invalid relative path: ") + PathStatusName(pathStatus);
				return false;
			}
			const std::string moduleRoot = JoinPath(modsRoot, moduleName);
			bool exists = false;
			if (IsSymlinkOrReparse(moduleRoot, exists) || !exists || !fs::is_directory(fs::path(moduleRoot))) {
				outError = "module directory missing or unsafe";
				return false;
			}
			const fs::path rootPath(moduleRoot);
			fs::path current = rootPath;
			size_t start = 0;
			std::string finalComponent;
			while (start <= relPath.size()) {
				const size_t slash = relPath.find('/', start);
				finalComponent = slash == std::string::npos ? relPath.substr(start) : relPath.substr(start, slash - start);
				current /= fs::path(finalComponent);
				bool componentExists = false;
				if (IsSymlinkOrReparse(current.generic_string(), componentExists)) {
					outError = "symlink/reparse point in module path";
					return false;
				}
				if (!componentExists) {
					outError = "module file missing";
					return false;
				}
				if (slash == std::string::npos) {
					break;
				}
				if (!fs::is_directory(current)) {
					outError = "module path component is not a directory";
					return false;
				}
				start = slash + 1;
			}
			std::error_code ec;
			const fs::file_status fileStatus = fs::symlink_status(current, ec);
			if (ec || !fs::is_regular_file(fileStatus) || fs::is_symlink(fileStatus)) {
				outError = "module path is not a regular file";
				return false;
			}
			const uintmax_t fileSize = fs::file_size(current, ec);
			if (ec || fileSize > c_MaxFileBytes) {
				outError = "module file size invalid or exceeds sync limit";
				return false;
			}
			if (!ValidateChunkRange(static_cast<uint64_t>(fileSize), offset, length)) {
				outError = "chunk request out of range";
				return false;
			}
			std::ifstream file(current, std::ios::binary);
			if (!file) {
				outError = "cannot open module file";
				return false;
			}
			file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
			if (!file) {
				outError = "cannot seek module file";
				return false;
			}
			outBytes.resize(length);
			file.read(reinterpret_cast<char*>(outBytes.data()), static_cast<std::streamsize>(length));
			if (file.gcount() != static_cast<std::streamsize>(length)) {
				outBytes.clear();
				outError = "short read of module file";
				return false;
			}
			outChunkHash = Sha256::HashBytes(std::span<const uint8_t>(outBytes.data(), outBytes.size()));
			return true;
		}

		ClientStaging::ClientStaging() = default;

		ClientStaging::~ClientStaging() {
			Cleanup();
		}

		bool ClientStaging::Begin(const std::string& modsRoot, uint32_t sessionId, std::string& outError) {
			outError.clear();
			Cleanup();
			if (sessionId == 0) {
				outError = "session id must be non-zero";
				return false;
			}
			if (!PrepareStagingRoot(modsRoot, outError)) {
				return false;
			}
			m_ModsRoot = modsRoot;
			if (!m_ModsRoot.empty() && m_ModsRoot.back() != '/' && m_ModsRoot.back() != '\\') {
				m_ModsRoot.push_back('/');
			}
			m_SessionId = sessionId;
			m_SessionRoot = GetStagingRoot(m_ModsRoot);
			m_SessionDirectory = GetSessionStagingDir(m_ModsRoot, sessionId);
			bool sessionExists = false;
			if (IsSymlinkOrReparse(m_SessionDirectory, sessionExists)) {
				outError = "staging session path is a symlink/reparse point";
				m_ModsRoot.clear();
				m_SessionRoot.clear();
				m_SessionDirectory.clear();
				m_SessionId = 0;
				return false;
			}
			if (sessionExists) {
				// Never reuse a stale/non-empty staging session: remove it safely (fail closed on links).
				if (!RemoveTreeSafely(m_SessionDirectory, outError)) {
					m_ModsRoot.clear();
					m_SessionRoot.clear();
					m_SessionDirectory.clear();
					m_SessionId = 0;
					return false;
				}
			}
			std::string fullPath;
			if (!EnsureSafeDirectoryTree(m_SessionRoot, Hex8(sessionId), fullPath, outError)) {
				m_ModsRoot.clear();
				m_SessionRoot.clear();
				m_SessionDirectory.clear();
				m_SessionId = 0;
				return false;
			}
			m_SessionDirectory = fullPath;
			m_FilesCompleted = 0;
			m_TotalFileCount = 0;
			m_BytesReceived = 0;
			m_TotalBytesDeclared = 0;
			m_Active = true;
			return true;
		}

		void ClientStaging::Cleanup() {
			if (m_Active && !m_ModsRoot.empty() && m_SessionId != 0) {
				CleanupSessionStaging(m_ModsRoot, m_SessionId);
			}
			m_Modules.clear();
			m_SessionRoot.clear();
			m_SessionDirectory.clear();
			m_SessionId = 0;
			m_FilesCompleted = 0;
			m_TotalFileCount = 0;
			m_BytesReceived = 0;
			m_TotalBytesDeclared = 0;
			m_Active = false;
		}

		bool ClientStaging::PrepareModule(const std::string& moduleName, std::string& outError) {
			outError.clear();
			if (!m_Active) {
				outError = "staging session not active";
				return false;
			}
			PathStatus status = PathStatus::Ok;
			if (!ValidateModuleName(moduleName, status)) {
				outError = std::string("invalid module name: ") + PathStatusName(status);
				return false;
			}
			if (IsOfficialModuleName(moduleName)) {
				outError = "official modules are never install targets";
				return false;
			}
			for (const auto& [existingName, existingState]: m_Modules) {
				(void)existingState;
				if (existingName != moduleName && EqualsIgnoreCase(existingName, moduleName)) {
					outError = std::string("module name collides case-insensitively with ") + existingName;
					return false;
				}
			}
			std::string existingTargetName;
			if (HasCaseInsensitiveChild(m_ModsRoot, moduleName, existingTargetName)) {
				outError = "module target collides case-insensitively with existing entry" + (existingTargetName.empty() ? std::string() : (": " + existingTargetName));
				return false;
			}
			if (m_Modules.size() >= c_MaxSyncModules && m_Modules.find(moduleName) == m_Modules.end()) {
				outError = "too many modules in one sync session";
				return false;
			}
			auto existing = m_Modules.find(moduleName);
			if (existing != m_Modules.end()) {
				existing->second.Prepared = true;
				return true;
			}
			const std::string relative = Hex8(m_SessionId) + "/" + moduleName;
			std::string stagedDirectory;
			if (!EnsureSafeDirectoryTree(m_SessionRoot, relative, stagedDirectory, outError)) {
				return false;
			}
			ModuleState state;
			state.Prepared = true;
			state.StagedDirectory = stagedDirectory;
			m_Modules.emplace(moduleName, std::move(state));
			return true;
		}

		bool ClientStaging::PrepareFile(const std::string& moduleName, const std::string& relPath, uint64_t size, const Sha256::Digest& expectedHash, std::string& outError) {
			outError.clear();
			if (!m_Active) {
				outError = "staging session not active";
				return false;
			}
			auto moduleIt = m_Modules.find(moduleName);
			if (moduleIt == m_Modules.end() || !moduleIt->second.Prepared) {
				outError = "module not prepared";
				return false;
			}
			PathStatus status = PathStatus::Ok;
			if (!ValidateRelativePath(relPath, status)) {
				outError = std::string("invalid relative path: ") + PathStatusName(status);
				return false;
			}
			if (size > c_MaxFileBytes) {
				outError = "file exceeds max sync file size";
				return false;
			}
			if (m_TotalFileCount >= c_MaxFiles) {
				outError = "sync exceeds max file count";
				return false;
			}
			if (size > c_MaxTotalBytes || m_TotalBytesDeclared > c_MaxTotalBytes - size) {
				outError = "sync exceeds max total bytes";
				return false;
			}
			const std::string loweredNew = ToLowerAscii(relPath);
			for (const auto& [existingPath, existingState]: moduleIt->second.Files) {
				(void)existingState;
				const std::string loweredExisting = ToLowerAscii(existingPath);
				if (loweredExisting == loweredNew) {
					outError = "duplicate file path (case-insensitive)";
					return false;
				}
				if (loweredNew.size() > loweredExisting.size() && loweredNew.compare(0, loweredExisting.size(), loweredExisting) == 0 && loweredNew[loweredExisting.size()] == '/') {
					outError = "file/directory path conflict";
					return false;
				}
				if (loweredExisting.size() > loweredNew.size() && loweredExisting.compare(0, loweredNew.size(), loweredNew) == 0 && loweredExisting[loweredNew.size()] == '/') {
					outError = "directory/file path conflict";
					return false;
				}
			}
			std::string parentRelative;
			const size_t lastSlash = relPath.rfind('/');
			if (lastSlash != std::string::npos) {
				parentRelative = relPath.substr(0, lastSlash);
			}
			const std::string relativeModuleDir = Hex8(m_SessionId) + "/" + moduleName;
			std::string moduleRootFull;
			if (!EnsureSafeDirectoryTree(m_SessionRoot, relativeModuleDir, moduleRootFull, outError)) {
				return false;
			}
			std::string parentFull = moduleRootFull;
			if (!parentRelative.empty()) {
				if (!EnsureSafeDirectoryTree(moduleRootFull, parentRelative, parentFull, outError)) {
					return false;
				}
			}
			const std::string fileName = lastSlash == std::string::npos ? relPath : relPath.substr(lastSlash + 1);
			const std::string fullPath = JoinPath(parentFull, fileName);
			bool fileExists = false;
			if (IsSymlinkOrReparse(fullPath, fileExists) || fileExists) {
				outError = "staged file already exists";
				return false;
			}
			if (size == 0) {
				// Zero-byte files still create a concrete empty staged file (verified by FinishFile and FinalizeModule).
				std::ofstream emptyFile(fullPath, std::ios::binary | std::ios::trunc);
				if (!emptyFile) {
					outError = "cannot create empty staged file";
					return false;
				}
				emptyFile.flush();
				if (!emptyFile) {
					outError = "cannot write empty staged file";
					return false;
				}
				emptyFile.close();
				std::error_code sizeError;
				const uintmax_t writtenSize = fs::file_size(fs::path(fullPath), sizeError);
				if (sizeError || writtenSize != 0) {
					outError = "empty staged file verification failed";
					return false;
				}
			}
			FileState file;
			file.Size = size;
			file.ExpectedHash = expectedHash;
			file.Hasher = std::make_unique<Sha256::Hasher>();
			file.StagedPath = fullPath;
			moduleIt->second.Files.emplace(relPath, std::move(file));
			++m_TotalFileCount;
			m_TotalBytesDeclared += size;
			return true;
		}

		bool ClientStaging::ApplyChunk(const std::string& moduleName, const std::string& relPath, uint64_t offset, const uint8_t* data, size_t length, const Sha256::Digest& chunkHash, std::string& outError) {
			outError.clear();
			if (!m_Active) {
				outError = "staging session not active";
				return false;
			}
			auto moduleIt = m_Modules.find(moduleName);
			if (moduleIt == m_Modules.end()) {
				outError = "module not prepared";
				return false;
			}
			auto fileIt = moduleIt->second.Files.find(relPath);
			if (fileIt == moduleIt->second.Files.end()) {
				outError = "file not prepared";
				return false;
			}
			FileState& file = fileIt->second;
			if (file.Complete) {
				outError = "file already complete";
				return false;
			}
			if (data == nullptr || length == 0 || length > c_MaxChunkBytes) {
				outError = "invalid chunk length";
				return false;
			}
			if (offset != file.Received) {
				outError = "non-sequential chunk offset";
				return false;
			}
			if (offset > file.Size || static_cast<uint64_t>(length) > file.Size - offset) {
				outError = "chunk exceeds file size";
				return false;
			}
			if (!VerifyChunkHash(std::span<const uint8_t>(data, length), chunkHash)) {
				outError = "chunk hash mismatch";
				return false;
			}
			std::ofstream output(file.StagedPath, std::ios::binary | std::ios::app);
			if (!output) {
				outError = "cannot open staged file for writing";
				return false;
			}
			output.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(length));
			output.flush();
			if (!output) {
				outError = "cannot write staged file";
				return false;
			}
			output.close();
			file.Hasher->Update(data, length);
			file.Received += static_cast<uint64_t>(length);
			m_BytesReceived += static_cast<uint64_t>(length);
			return true;
		}

		bool ClientStaging::FinishFile(const std::string& moduleName, const std::string& relPath, std::string& outError) {
			outError.clear();
			if (!m_Active) {
				outError = "staging session not active";
				return false;
			}
			auto moduleIt = m_Modules.find(moduleName);
			if (moduleIt == m_Modules.end()) {
				outError = "module not prepared";
				return false;
			}
			auto fileIt = moduleIt->second.Files.find(relPath);
			if (fileIt == moduleIt->second.Files.end()) {
				outError = "file not prepared";
				return false;
			}
			FileState& file = fileIt->second;
			if (file.Complete) {
				return true;
			}
			if (file.Received != file.Size) {
				outError = "file size mismatch";
				return false;
			}
			if (file.Size == 0) {
				std::error_code sizeError;
				bool stagedExists = false;
				if (IsSymlinkOrReparse(file.StagedPath, stagedExists) || !stagedExists) {
					outError = "empty staged file missing or unsafe";
					return false;
				}
				const uintmax_t stagedSize = fs::file_size(fs::path(file.StagedPath), sizeError);
				if (sizeError || stagedSize != 0) {
					outError = "empty staged file is not zero bytes";
					return false;
				}
			}
			const Sha256::Digest actual = file.Hasher->Final();
			if (!Sha256::Equal(actual, file.ExpectedHash)) {
				outError = "file hash mismatch";
				return false;
			}
			file.Complete = true;
			++m_FilesCompleted;
			return true;
		}

		bool ClientStaging::FinalizeModule(const std::string& moduleName, const Sha256::Digest& expectedModuleDigest, bool overwriteConsent, InstallResult& outResult, std::string& outError) {
			outError.clear();
			outResult = InstallResult::Failed;
			if (!m_Active) {
				outError = "staging session not active";
				return false;
			}
			auto moduleIt = m_Modules.find(moduleName);
			if (moduleIt == m_Modules.end() || !moduleIt->second.Prepared) {
				outError = "module not prepared";
				return false;
			}
			ModuleState& moduleState = moduleIt->second;
			const std::string stagedDirectory = moduleState.StagedDirectory;
			auto failStaged = [&](const std::string& message) {
				outError = message;
				outResult = InstallResult::Failed;
				std::string cleanupError;
				RemoveTreeSafely(stagedDirectory, cleanupError);
				m_Modules.erase(moduleName);
				return false;
			};
			if (moduleState.Files.empty()) {
				return failStaged("module has no files");
			}
			ModManifest::ModuleRecord record;
			record.Name = moduleName;
			record.Kind = ModManifest::ModuleKind::User;
			record.RootRelativePath = "Mods/" + moduleName;
			for (const auto& [path, fileState]: moduleState.Files) {
				if (!fileState.Complete) {
					return failStaged("module has incomplete files");
				}
				ModManifest::FileRecord fileRecord;
				fileRecord.Path = path;
				fileRecord.Size = fileState.Size;
				fileRecord.Hash = fileState.ExpectedHash;
				record.Files.push_back(std::move(fileRecord));
			}
			ModManifest::CanonicalizeModule(record);
			if (!Sha256::Equal(record.Digest, expectedModuleDigest)) {
				return failStaged("module digest mismatch");
			}

			// Verify the staged directory contains exactly the expected file/size/hash set and directory set
			// (fail closed on symlinks/reparse points, extra/missing files, unexpected empty/extra directories,
			// directories masquerading as files, or mutations).
			std::map<std::string, uint64_t> stagedFiles;
			std::set<std::string> stagedDirectories;
			{
				std::error_code ec;
				bool stagedExists = false;
				if (IsSymlinkOrReparse(stagedDirectory, stagedExists) || !stagedExists) {
					return failStaged("staged module directory missing or unsafe");
				}
				std::vector<fs::path> pending;
				pending.push_back(fs::path(stagedDirectory));
				for (size_t index = 0; index < pending.size(); ++index) {
					fs::directory_iterator iterator(pending[index], ec);
					if (ec) {
						return failStaged("cannot enumerate staged module directory: " + ec.message());
					}
					const fs::directory_iterator endIterator;
					while (iterator != endIterator) {
						const fs::directory_entry entry = *iterator;
						iterator.increment(ec);
						if (ec) {
							return failStaged("cannot enumerate staged module directory: " + ec.message());
						}
						bool entryExists = false;
						if (IsSymlinkOrReparse(entry.path().generic_string(), entryExists)) {
							return failStaged("staged module contains a symlink/reparse point");
						}
						const fs::file_status status = fs::symlink_status(entry.path(), ec);
						if (ec || fs::is_symlink(status)) {
							return failStaged("cannot stat staged module entry");
						}
						if (fs::is_directory(status)) {
							const std::string relativeDirectory = MakeGenericRelative(stagedDirectory, entry.path());
							PathStatus stagedDirectoryStatus = PathStatus::Ok;
							if (relativeDirectory.empty() || relativeDirectory.front() == '/' || relativeDirectory.rfind("../", 0) == 0 || relativeDirectory.find('\\') != std::string::npos || !ValidateRelativePath(relativeDirectory, stagedDirectoryStatus) || !stagedDirectories.insert(relativeDirectory).second) {
								return failStaged("staged module contains an invalid or non-canonical directory path");
							}
							pending.push_back(entry.path());
							continue;
						}
						if (!fs::is_regular_file(status)) {
							return failStaged("staged module contains a non-regular entry");
						}
						const std::string relative = MakeGenericRelative(stagedDirectory, entry.path());
						PathStatus stagedPathStatus = PathStatus::Ok;
						if (relative.empty() || relative.front() == '/' || relative.rfind("../", 0) == 0 || relative.find('\\') != std::string::npos || !ValidateRelativePath(relative, stagedPathStatus) || !stagedFiles.emplace(relative, 0).second) {
							return failStaged("staged module contains an invalid or non-canonical entry path");
						}
						const uintmax_t fileSize = entry.file_size(ec);
						if (ec) {
							return failStaged("cannot stat staged module file");
						}
						stagedFiles[relative] = static_cast<uint64_t>(fileSize);
					}
				}
			}
			std::set<std::string> expectedDirectories;
			for (const auto& [path, fileState]: moduleState.Files) {
				(void)fileState;
				size_t slash = path.find('/');
				while (slash != std::string::npos) {
					expectedDirectories.insert(path.substr(0, slash));
					slash = path.find('/', slash + 1);
				}
			}
			for (const std::string& stagedDirectoryPath: stagedDirectories) {
				if (expectedDirectories.find(stagedDirectoryPath) == expectedDirectories.end()) {
					return failStaged("staged module contains an unexpected directory: " + stagedDirectoryPath);
				}
			}
			if (stagedFiles.size() != moduleState.Files.size()) {
				return failStaged("staged module file set differs from expected files");
			}
			for (const auto& [path, fileState]: moduleState.Files) {
				const auto found = stagedFiles.find(path);
				if (found == stagedFiles.end() || found->second != fileState.Size) {
					return failStaged("staged module file missing or size mismatch: " + path);
				}
				Sha256::Digest actualHash{};
				uint64_t actualSize = 0;
				std::string hashError;
				if (!ComputeFileHash(JoinPath(stagedDirectory, path), fileState.Size, actualHash, actualSize, hashError) || actualSize != fileState.Size || !Sha256::Equal(actualHash, fileState.ExpectedHash)) {
					return failStaged("staged module file hash verification failed: " + path);
				}
			}

			const std::string target = JoinPath(m_ModsRoot, moduleName);
			std::string collidingName;
			if (HasCaseInsensitiveChild(m_ModsRoot, moduleName, collidingName)) {
				return failStaged("install target collides case-insensitively with existing entry");
			}
			bool targetExists = false;
			if (IsSymlinkOrReparse(target, targetExists)) {
				return failStaged("install target is a symlink/reparse point");
			}
			if (targetExists) {
				std::error_code targetStatusError;
				const fs::file_status targetStatus = fs::symlink_status(fs::path(target), targetStatusError);
				if (targetStatusError || fs::is_symlink(targetStatus) || (!fs::is_directory(targetStatus) && !fs::is_regular_file(targetStatus))) {
					return failStaged("install target is not a regular file or directory");
				}
				const bool targetIsDirectory = fs::is_directory(targetStatus);
				ModManifest::ModuleRecord existingRecord;
				std::string scanError;
				if (targetIsDirectory && ModManifest::ScanModuleDirectory(target, moduleName, ModManifest::ModuleKind::User, "Mods/" + moduleName, existingRecord, scanError)) {
					if (Sha256::Equal(existingRecord.Digest, expectedModuleDigest)) {
						std::string cleanupError;
						RemoveTreeSafely(stagedDirectory, cleanupError);
						m_Modules.erase(moduleIt);
						outResult = InstallResult::OkSameContent;
						return true;
					}
				}
				if (!overwriteConsent) {
					outResult = InstallResult::RequiresOverwriteConsent;
					return true;
				}
				// Backup path is outside the staging cleanup root: Mods/.backup/<session>/<module>.backup.
				std::string backupDirectory;
				if (!EnsureSafeDirectoryTree(GetBackupRoot(m_ModsRoot), Hex8(m_SessionId), backupDirectory, outError)) {
					return failStaged("cannot prepare backup directory: " + outError);
				}
				const std::string backupPath = JoinPath(backupDirectory, moduleName + ".backup");
				bool backupExists = false;
				if (IsSymlinkOrReparse(backupPath, backupExists) || backupExists) {
					return failStaged("backup path already exists or is unsafe");
				}
				std::error_code ec;
				fs::rename(fs::path(target), fs::path(backupPath), ec);
				if (ec) {
					return failStaged("cannot move existing module aside: " + ec.message());
				}
				ec.clear();
				fs::rename(fs::path(stagedDirectory), fs::path(target), ec);
				if (ec) {
					const std::string installError = ec.message();
					std::error_code restoreError;
					fs::rename(fs::path(backupPath), fs::path(target), restoreError);
					if (restoreError) {
						outError = "cannot install module: " + installError + "; restore failed (" + restoreError.message() + "); backup preserved at " + backupPath;
						outResult = InstallResult::Failed;
						std::string cleanupError;
						RemoveTreeSafely(stagedDirectory, cleanupError);
						m_Modules.erase(moduleName);
						return false; // Never delete or overwrite the retained backup after a failed restore.
					}
					return failStaged("cannot install module: " + installError);
				}
				std::string cleanupError;
				RemoveBackupPathSafely(backupPath, cleanupError);
				std::error_code removeDirError;
				fs::remove(fs::path(backupDirectory), removeDirError); // Empty only.
				fs::remove(fs::path(GetBackupRoot(m_ModsRoot)), removeDirError); // Empty only.
				m_Modules.erase(moduleIt);
				outResult = InstallResult::OkInstalled;
				return true;
			}
			std::error_code ec;
			fs::rename(fs::path(stagedDirectory), fs::path(target), ec);
			if (ec) {
				return failStaged("cannot install module: " + ec.message());
			}
			m_Modules.erase(moduleIt);
			outResult = InstallResult::OkInstalled;
			return true;
		}

		bool ClientStaging::IsModulePrepared(const std::string& moduleName) const {
			const auto it = m_Modules.find(moduleName);
			return it != m_Modules.end() && it->second.Prepared;
		}

		bool ClientStaging::IsFileComplete(const std::string& moduleName, const std::string& relPath) const {
			const auto moduleIt = m_Modules.find(moduleName);
			if (moduleIt == m_Modules.end()) {
				return false;
			}
			const auto fileIt = moduleIt->second.Files.find(relPath);
			return fileIt != moduleIt->second.Files.end() && fileIt->second.Complete;
		}

	} // namespace ModSync

} // namespace RTE
