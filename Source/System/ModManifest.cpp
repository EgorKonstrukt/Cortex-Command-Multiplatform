#include "ModManifest.h"

#include "DataModule.h"
#include "ModSync.h"
#include "PresetMan.h"
#include "SettingsMan.h"
#include "System.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <unordered_set>
#include <utility>

namespace RTE {

	namespace ModManifest {

		namespace {

			namespace fs = std::filesystem;

			constexpr size_t c_MaxDiffListLines = 128;
			constexpr size_t c_CacheMaxModules = c_MaxModules;
			constexpr size_t c_CacheMaxFilesPerModule = c_MaxFilesPerModule;

			void AppendU8(std::vector<uint8_t>& bytes, uint8_t value) {
				bytes.push_back(value);
			}

			void AppendU16LE(std::vector<uint8_t>& bytes, uint16_t value) {
				bytes.push_back(static_cast<uint8_t>(value & 0xFFU));
				bytes.push_back(static_cast<uint8_t>((value >> 8) & 0xFFU));
			}

			void AppendU32LE(std::vector<uint8_t>& bytes, uint32_t value) {
				for (int shift = 0; shift < 32; shift += 8) {
					bytes.push_back(static_cast<uint8_t>((value >> shift) & 0xFFU));
				}
			}

			void AppendU64LE(std::vector<uint8_t>& bytes, uint64_t value) {
				for (int shift = 0; shift < 64; shift += 8) {
					bytes.push_back(static_cast<uint8_t>((value >> shift) & 0xFFU));
				}
			}

			void AppendBytes(std::vector<uint8_t>& bytes, const void* data, size_t size) {
				const auto* pointer = static_cast<const uint8_t*>(data);
				bytes.insert(bytes.end(), pointer, pointer + size);
			}

			bool AppendBoundedString(std::vector<uint8_t>& bytes, const std::string& text) {
				if (text.size() > 0xFFFFU) {
					return false;
				}
				AppendU16LE(bytes, static_cast<uint16_t>(text.size()));
				if (!text.empty()) {
					AppendBytes(bytes, text.data(), text.size());
				}
				return true;
			}

			bool ReadU8(size_t& offset, const std::vector<uint8_t>& bytes, uint8_t& outValue) {
				if (offset + 1 > bytes.size()) {
					return false;
				}
				outValue = bytes[offset++];
				return true;
			}

			bool ReadU16LE(size_t& offset, const std::vector<uint8_t>& bytes, uint16_t& outValue) {
				if (offset + 2 > bytes.size()) {
					return false;
				}
				outValue = static_cast<uint16_t>(bytes[offset]) | static_cast<uint16_t>(static_cast<uint16_t>(bytes[offset + 1]) << 8);
				offset += 2;
				return true;
			}

			bool ReadU32LE(size_t& offset, const std::vector<uint8_t>& bytes, uint32_t& outValue) {
				if (offset + 4 > bytes.size()) {
					return false;
				}
				outValue = static_cast<uint32_t>(bytes[offset]) | (static_cast<uint32_t>(bytes[offset + 1]) << 8) | (static_cast<uint32_t>(bytes[offset + 2]) << 16) | (static_cast<uint32_t>(bytes[offset + 3]) << 24);
				offset += 4;
				return true;
			}

			bool ReadU64LE(size_t& offset, const std::vector<uint8_t>& bytes, uint64_t& outValue) {
				if (offset + 8 > bytes.size()) {
					return false;
				}
				uint64_t value = 0;
				for (int index = 7; index >= 0; --index) {
					value = (value << 8) | static_cast<uint64_t>(bytes[offset + static_cast<size_t>(index)]);
				}
				offset += 8;
				outValue = value;
				return true;
			}

			bool ReadBoundedString(size_t& offset, const std::vector<uint8_t>& bytes, size_t maxBytes, std::string& outValue) {
				uint16_t length = 0;
				if (!ReadU16LE(offset, bytes, length) || length > maxBytes || offset + length > bytes.size()) {
					return false;
				}
				outValue.assign(reinterpret_cast<const char*>(bytes.data() + offset), length);
				offset += length;
				return true;
			}

			int64_t FileMtime(const fs::path& path) {
				std::error_code ec;
				const fs::file_time_type writeTime = fs::last_write_time(path, ec);
				if (ec) {
					return 0;
				}
				return static_cast<int64_t>(writeTime.time_since_epoch().count());
			}

			std::string ToLowerCopy(std::string_view input) {
				std::string result(input);
				std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) { return static_cast<char>(character >= 'A' && character <= 'Z' ? character - 'A' + 'a' : character); });
				return result;
			}

			/// Validates UTF-8 encoding and rejects ASCII/C1 control characters (U+0000-U+001F, U+007F-U+009F).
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
							return true; // Overlong.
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
						return true; // C1 controls are never portable path/name characters.
					}
				}
				return false;
			}

			bool IsPortablePathComponent(std::string_view component) {
				if (component.empty() || component == "." || component == "..") {
					return false;
				}
				if (HasControlOrInvalidUtf8(component)) {
					return false;
				}
				for (const char character: component) {
					switch (character) {
						case '\\':
						case '/':
						case ':':
						case '*':
						case '?':
						case '"':
						case '<':
						case '>':
						case '|':
							return false;
						default:
							break;
					}
				}
				if (component.back() == '.' || component.back() == ' ') {
					return false;
				}
				std::string base = ToLowerCopy(component);
				const size_t dot = base.find('.');
				if (dot != std::string::npos) {
					base.resize(dot);
				}
				if (base == "con" || base == "prn" || base == "aux" || base == "nul" || base == "conin$" || base == "conout$") {
					return false;
				}
				if ((base.size() == 4 && (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0) && base[3] >= '0' && base[3] <= '9')) {
					return false;
				}
				return true;
			}

			bool IsPortableRelativePath(std::string_view path) {
				if (path.empty()) {
					return false;
				}
				size_t start = 0;
				while (start <= path.size()) {
					const size_t slash = path.find('/', start);
					const std::string_view component = slash == std::string_view::npos ? path.substr(start) : path.substr(start, slash - start);
					if (!IsPortablePathComponent(component)) {
						return false;
					}
					if (slash == std::string_view::npos) {
						break;
					}
					start = slash + 1;
				}
				return true;
			}

			struct FileMeta {
				std::string Path;
				uint64_t Size = 0;
				int64_t Mtime = 0;
			};

			struct ScanResult {
				std::vector<FileMeta> Metas; //!< Sorted canonical relative paths.
			};

			std::string MakeGenericRelative(const fs::path& root, const fs::path& filePath) {
				std::string relative = filePath.lexically_relative(root).generic_string();
				std::replace(relative.begin(), relative.end(), '\\', '/');
				while (!relative.empty() && relative.front() == '/') {
					relative.erase(relative.begin());
				}
				return relative;
			}

			size_t CountComponents(const std::string& path) {
				if (path.empty()) {
					return 0;
				}
				size_t components = 1;
				for (const char character: path) {
					if (character == '/') {
						++components;
					}
				}
				return components;
			}

			bool CollectFileMetas(const fs::path& root, const std::string& moduleName, std::vector<FileMeta>& outMetas, std::string& outError) {
				outMetas.clear();
				std::error_code ec;
				const std::string rootString = root.generic_string();
				bool rootExists = false;
				if (ModSync::IsSymlinkOrReparse(rootString, rootExists)) {
					outError = "module root is a symlink/reparse point or unreadable: " + moduleName;
					return false;
				}
				if (!rootExists) {
					outError = "module directory missing: " + moduleName;
					return false;
				}
				const fs::file_status rootStatus = fs::symlink_status(root, ec);
				if (ec || fs::is_symlink(rootStatus) || !fs::is_directory(rootStatus)) {
					outError = "module root is not a plain directory: " + moduleName;
					return false;
				}
				std::vector<fs::path> pendingDirectories;
				pendingDirectories.push_back(root);
				while (!pendingDirectories.empty()) {
					fs::path directory = pendingDirectories.back();
					pendingDirectories.pop_back();
					fs::directory_iterator iterator(directory, ec);
					if (ec) {
						outError = "cannot enumerate module directory " + moduleName + ": " + ec.message();
						return false;
					}
					const fs::directory_iterator endIterator;
					while (iterator != endIterator) {
						const fs::directory_entry entry = *iterator;
						iterator.increment(ec);
						if (ec) {
							outError = "cannot enumerate module directory " + moduleName + ": " + ec.message();
							return false;
						}
						const std::string entryPath = entry.path().generic_string();
						bool entryExists = false;
						if (ModSync::IsSymlinkOrReparse(entryPath, entryExists)) {
							outError = "module contains a symlink/reparse point or unreadable entry: " + moduleName;
							return false;
						}
						if (!entryExists) {
							outError = "module entry disappeared during scan: " + moduleName;
							return false;
						}
						const fs::file_status status = fs::symlink_status(entry.path(), ec);
						if (ec || fs::is_symlink(status)) {
							outError = "cannot stat module entry " + moduleName + ": " + ec.message();
							return false;
						}
						const std::string rawName = entry.path().filename().string();
						if (rawName.find('\\') != std::string::npos) {
							outError = "module entry contains a backslash: " + moduleName;
							return false;
						}
						const std::string relative = MakeGenericRelative(root, entry.path());
						if (relative.empty()) {
							outError = "module entry has an empty relative path: " + moduleName;
							return false;
						}
						if (IsVolatilePath(relative)) {
							continue; // Documented volatile/hidden/log exclusions (not part of the manifest).
						}
						if (!IsPortableRelativePath(relative)) {
							outError = "module entry path is not portable: " + moduleName + "/" + relative;
							return false;
						}
						if (relative.size() > c_MaxRelativePathBytes || CountComponents(relative) > c_MaxPathComponents) {
							outError = "module file path exceeds manifest limits: " + moduleName + "/" + relative;
							return false;
						}
						if (fs::is_directory(status)) {
							pendingDirectories.push_back(entry.path());
							continue;
						}
						if (!fs::is_regular_file(status)) {
							outError = "module contains unsupported non-regular entry: " + moduleName;
							return false;
						}
						const uintmax_t fileSize = entry.file_size(ec);
						if (ec) {
							outError = "cannot stat module file " + moduleName + "/" + relative;
							return false;
						}
						FileMeta meta;
						meta.Path = relative;
						meta.Size = static_cast<uint64_t>(fileSize);
						meta.Mtime = FileMtime(entry.path());
						if (outMetas.size() >= c_MaxFilesPerModule) {
							outError = "module exceeds max file count: " + moduleName;
							return false;
						}
						outMetas.push_back(std::move(meta));
					}
				}
				std::sort(outMetas.begin(), outMetas.end(), [](const FileMeta& left, const FileMeta& right) { return left.Path < right.Path; });
				return true;
			}

			bool HashFile(const fs::path& filePath, uint64_t expectedSize, Sha256::Digest& outDigest, std::string& outError) {
				std::ifstream file(filePath, std::ios::binary);
				if (!file) {
					outError = "cannot open module file for hashing: " + filePath.generic_string();
					return false;
				}
				Sha256::Hasher hasher;
				std::array<char, 65536> buffer{};
				uint64_t total = 0;
				for (;;) {
					file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
					const std::streamsize got = file.gcount();
					if (got > 0) {
						total += static_cast<uint64_t>(got);
						if (total > expectedSize) {
							outError = "module file changed while hashing: " + filePath.generic_string();
							return false;
						}
						hasher.Update(reinterpret_cast<const uint8_t*>(buffer.data()), static_cast<size_t>(got));
					}
					if (!file) {
						break;
					}
				}
				if (!file.eof() || total != expectedSize) {
					outError = "module file changed or unreadable while hashing: " + filePath.generic_string();
					return false;
				}
				outDigest = hasher.Final();
				return true;
			}

			const ModuleRecord* FindCached(const std::vector<ModuleRecord>& cached, const ModuleSource& source) {
				for (const ModuleRecord& module: cached) {
					if (module.Name == source.Name && module.Kind == source.Kind) {
						return &module;
					}
				}
				return nullptr;
			}

			bool CachedMatchesMetas(const ModuleRecord& cached, const std::vector<FileMeta>& metas) {
				if (cached.Files.size() != metas.size()) {
					return false;
				}
				for (size_t index = 0; index < metas.size(); ++index) {
					const FileRecord& file = cached.Files[index];
					const FileMeta& meta = metas[index];
					if (file.Path != meta.Path || file.Size != meta.Size || file.Mtime != meta.Mtime) {
						return false;
					}
				}
				return true;
			}

			std::string ModuleKey(ModuleKind kind, const std::string& name) {
				return std::string(kind == ModuleKind::Official ? "O:" : "U:") + name;
			}

		} // namespace
		bool IsVolatilePath(std::string_view relativePath) {
			if (relativePath.empty()) {
				return true;
			}
			std::string_view remaining = relativePath;
			while (!remaining.empty()) {
				const size_t slash = remaining.find('/');
				const std::string_view component = slash == std::string_view::npos ? remaining : remaining.substr(0, slash);
				if (component.empty() || component.front() == '.') {
					return true; // Hidden files/directories (includes .DS_Store, .git, .staging).
				}
				const std::string lowered = ToLowerCopy(component);
				if (lowered == "thumbs.db" || lowered == "desktop.ini" || lowered == "!new") {
					return true;
				}
				if (slash == std::string_view::npos) {
					if (lowered.size() >= 4 && lowered.compare(lowered.size() - 4, 4, ".log") == 0) {
						return true;
					}
					break;
				}
				remaining = remaining.substr(slash + 1);
			}
			return false;
		}

		bool IsSafeModuleName(std::string_view name) {
			if (name.empty() || name.size() > c_MaxModuleNameBytes || name == "." || name == "..") {
				return false;
			}
			if (!IsPortablePathComponent(name)) {
				return false;
			}
			return true;
		}

		const std::vector<std::string_view>& OfficialModuleNames() {
			static const std::vector<std::string_view> c_OfficialNames = {"Base.rte", "Coalition.rte", "Imperatus.rte", "Techion.rte", "Dummy.rte", "Ronin.rte", "Browncoats.rte", "Uzira.rte", "MuIlaak.rte", "Missions.rte",
			                                                              "Ancients.rte", "Furry.rte", "Grey.rte", "Hunters.rte", "bf.rte", "biohazard.rte", "endlesswar.rte", "sergal.rte", "skaven.rte", "spf.rte", "untitled.rte", "vwa.rte", "xenobiology.rte"};
			return c_OfficialNames;
		}

		bool IsOfficialModuleName(std::string_view name) {
			static const std::unordered_set<std::string> c_OfficialLowerNames = [] {
				std::unordered_set<std::string> officialLowerNames;
				for (const std::string_view official: OfficialModuleNames()) {
					officialLowerNames.insert(ToLowerCopy(official));
				}
				return officialLowerNames;
			}();
			return c_OfficialLowerNames.contains(ToLowerCopy(name));
		}

		Sha256::Digest ComputeModuleDigest(const ModuleRecord& module) {
			std::vector<uint8_t> bytes;
			bytes.reserve(24 + module.Name.size() + module.Files.size() * 80);
			static constexpr char c_Prefix[] = "CCCMOD";
			AppendBytes(bytes, c_Prefix, 6);
			AppendU8(bytes, 0x00);
			AppendU32LE(bytes, c_ManifestVersion);
			AppendU8(bytes, static_cast<uint8_t>(module.Kind));
			if (!AppendBoundedString(bytes, module.Name) || module.Files.size() > 0xFFFFFFFFU) {
				return Sha256::Digest{};
			}
			AppendU32LE(bytes, static_cast<uint32_t>(module.Files.size()));
			for (const FileRecord& file: module.Files) {
				if (!AppendBoundedString(bytes, file.Path)) {
					return Sha256::Digest{};
				}
				AppendU64LE(bytes, file.Size);
				AppendBytes(bytes, file.Hash.data(), file.Hash.size());
			}
			return Sha256::HashBytes(bytes);
		}

		Sha256::Digest ComputeManifestDigest(const std::vector<ModuleRecord>& modules) {
			std::vector<const ModuleRecord*> sorted;
			sorted.reserve(modules.size());
			for (const ModuleRecord& module: modules) {
				sorted.push_back(&module);
			}
			std::sort(sorted.begin(), sorted.end(), [](const ModuleRecord* left, const ModuleRecord* right) {
				if (left->Name != right->Name) {
					return left->Name < right->Name;
				}
				return static_cast<uint8_t>(left->Kind) < static_cast<uint8_t>(right->Kind);
			});
			std::vector<uint8_t> bytes;
			static constexpr char c_Prefix[] = "CCCMAN";
			AppendBytes(bytes, c_Prefix, 6);
			AppendU8(bytes, 0x00);
			AppendU32LE(bytes, c_ManifestVersion);
			if (sorted.size() > 0xFFFFFFFFU) {
				return Sha256::Digest{};
			}
			AppendU32LE(bytes, static_cast<uint32_t>(sorted.size()));
			for (const ModuleRecord* module: sorted) {
				AppendU8(bytes, static_cast<uint8_t>(module->Kind));
				if (!AppendBoundedString(bytes, module->Name)) {
					return Sha256::Digest{};
				}
				const Sha256::Digest moduleDigest = ComputeModuleDigest(*module);
				AppendBytes(bytes, moduleDigest.data(), moduleDigest.size());
				if (module->Files.size() > 0xFFFFFFFFU) {
					return Sha256::Digest{};
				}
				AppendU32LE(bytes, static_cast<uint32_t>(module->Files.size()));
				uint64_t totalBytes = 0;
				for (const FileRecord& file: module->Files) {
					totalBytes += file.Size;
				}
				AppendU64LE(bytes, totalBytes);
			}
			return Sha256::HashBytes(bytes);
		}

		void CanonicalizeModule(ModuleRecord& module) {
			std::sort(module.Files.begin(), module.Files.end(), [](const FileRecord& left, const FileRecord& right) { return left.Path < right.Path; });
			uint64_t totalBytes = 0;
			for (const FileRecord& file: module.Files) {
				totalBytes += file.Size;
			}
			module.TotalBytes = totalBytes;
			module.Digest = ComputeModuleDigest(module);
		}

		void CanonicalizeManifest(Manifest& manifest) {
			manifest.Version = c_ManifestVersion;
			for (ModuleRecord& module: manifest.Modules) {
				CanonicalizeModule(module);
			}
			std::sort(manifest.Modules.begin(), manifest.Modules.end(), [](const ModuleRecord& left, const ModuleRecord& right) {
				if (left.Name != right.Name) {
					return left.Name < right.Name;
				}
				return static_cast<uint8_t>(left.Kind) < static_cast<uint8_t>(right.Kind);
			});
			manifest.Digest = ComputeManifestDigest(manifest.Modules);
		}

		Manifest BuildManifest(std::vector<ModuleRecord> modules) {
			Manifest manifest;
			manifest.Modules = std::move(modules);
			CanonicalizeManifest(manifest);
			return manifest;
		}

		std::vector<ModuleSummary> Summarize(const Manifest& manifest) {
			std::vector<ModuleSummary> summaries;
			summaries.reserve(manifest.Modules.size());
			for (const ModuleRecord& module: manifest.Modules) {
				ModuleSummary summary;
				summary.Name = module.Name;
				summary.Kind = module.Kind;
				summary.Digest = module.Digest;
				summary.FileCount = static_cast<uint32_t>(module.Files.size());
				summary.TotalBytes = module.TotalBytes;
				summaries.push_back(std::move(summary));
			}
			return summaries;
		}

		const ModuleRecord* FindModule(const Manifest& manifest, std::string_view name, ModuleKind kind) {
			for (const ModuleRecord& module: manifest.Modules) {
				if (module.Kind == kind && module.Name == name) {
					return &module;
				}
			}
			return nullptr;
		}

		DiffSummary Diff(const Manifest& local, const Manifest& remote) {
			DiffSummary summary;
			struct Pair {
				const ModuleRecord* Local = nullptr;
				const ModuleRecord* Remote = nullptr;
			};
			std::map<std::string, Pair> pairs;
			for (const ModuleRecord& module: local.Modules) {
				pairs[ModuleKey(module.Kind, module.Name)].Local = &module;
			}
			for (const ModuleRecord& module: remote.Modules) {
				pairs[ModuleKey(module.Kind, module.Name)].Remote = &module;
			}
			auto pushBounded = [](std::vector<std::string>& list, const std::string& line) {
				if (list.size() < c_MaxDiffListLines) {
					list.push_back(line);
				}
			};
			for (const auto& [key, pair]: pairs) {
				(void)key;
				if (!pair.Local && pair.Remote) {
					++summary.ModulesAdded;
					pushBounded(summary.AddedModules, pair.Remote->Name);
					for (const FileRecord& file: pair.Remote->Files) {
						++summary.FilesAdded;
						pushBounded(summary.AddedFiles, pair.Remote->Name + "/" + file.Path);
					}
					continue;
				}
				if (pair.Local && !pair.Remote) {
					++summary.ModulesRemoved;
					pushBounded(summary.RemovedModules, pair.Local->Name);
					for (const FileRecord& file: pair.Local->Files) {
						++summary.FilesRemoved;
						pushBounded(summary.RemovedFiles, pair.Local->Name + "/" + file.Path);
					}
					continue;
				}
				if (!pair.Local || !pair.Remote) {
					continue;
				}
				if (pair.Local->Digest == pair.Remote->Digest) {
					continue;
				}
				++summary.ModulesChanged;
				pushBounded(summary.ChangedModules, pair.Remote->Name);
				std::map<std::string, const FileRecord*> localFiles;
				std::map<std::string, const FileRecord*> remoteFiles;
				for (const FileRecord& file: pair.Local->Files) {
					localFiles[file.Path] = &file;
				}
				for (const FileRecord& file: pair.Remote->Files) {
					remoteFiles[file.Path] = &file;
				}
				std::set<std::string> allPaths;
				for (const auto& [path, file]: localFiles) {
					(void)file;
					allPaths.insert(path);
				}
				for (const auto& [path, file]: remoteFiles) {
					(void)file;
					allPaths.insert(path);
				}
				for (const std::string& path: allPaths) {
					const auto localIt = localFiles.find(path);
					const auto remoteIt = remoteFiles.find(path);
					if (localIt == localFiles.end() && remoteIt != remoteFiles.end()) {
						++summary.FilesAdded;
						pushBounded(summary.AddedFiles, pair.Remote->Name + "/" + path);
					} else if (localIt != localFiles.end() && remoteIt == remoteFiles.end()) {
						++summary.FilesRemoved;
						pushBounded(summary.RemovedFiles, pair.Local->Name + "/" + path);
					} else if (localIt != localFiles.end() && remoteIt != remoteFiles.end()) {
						if (localIt->second->Size != remoteIt->second->Size) {
							++summary.FilesResized;
							pushBounded(summary.ResizedFiles, pair.Remote->Name + "/" + path);
						} else if (!Sha256::Equal(localIt->second->Hash, remoteIt->second->Hash)) {
							++summary.FilesChanged;
							pushBounded(summary.ChangedFiles, pair.Remote->Name + "/" + path);
						}
					}
				}
			}
			return summary;
		}

		std::string DiffSummary::Format(size_t maxLines) const {
			std::string text = "mods +" + std::to_string(ModulesAdded) + " -" + std::to_string(ModulesRemoved) + " ~" + std::to_string(ModulesChanged) + "; files +" + std::to_string(FilesAdded) + " -" + std::to_string(FilesRemoved) + " ~" + std::to_string(FilesChanged) + " size=" + std::to_string(FilesResized);
			if (maxLines == 0) {
				return text;
			}
			std::vector<std::string> lines;
			auto appendAll = [&lines](char marker, const std::vector<std::string>& items) {
				for (const std::string& item: items) {
					lines.push_back(std::string(1, marker) + item);
				}
			};
			appendAll('+', AddedModules);
			appendAll('-', RemovedModules);
			appendAll('~', ChangedModules);
			appendAll('+', AddedFiles);
			appendAll('-', RemovedFiles);
			appendAll('~', ChangedFiles);
			appendAll('s', ResizedFiles);
			const size_t limit = std::min(maxLines, lines.size());
			for (size_t index = 0; index < limit; ++index) {
				text += "\n" + lines[index];
			}
			if (lines.size() > limit) {
				text += "\n... (" + std::to_string(lines.size() - limit) + " more)";
			}
			return text;
		}

		bool EnumerateActiveModuleSources(std::vector<ModuleSource>& outSources, std::string& outError) {
			outSources.clear();
			outError.clear();
			const std::string workingDirectory = System::GetWorkingDirectory();
			const std::string dataDirectory = System::GetDataDirectory();
			const std::string modDirectory = System::GetModDirectory();
			std::map<std::string, std::string> seenNames;
			auto addSource = [&](const std::string& name, ModuleKind kind) -> bool {
				if (!IsSafeModuleName(name)) {
					return true;
				}
				const std::string lowered = ToLowerCopy(name);
				const auto existingName = seenNames.find(lowered);
				if (existingName != seenNames.end()) {
					if (existingName->second != name) {
						outError = "case-insensitive module name collision: " + existingName->second + " / " + name;
						return false;
					}
					return true;
				}
				if (outSources.size() >= c_MaxModules) {
					outError = "active module count exceeds manifest limit (" + std::to_string(c_MaxModules) + ")";
					return false;
				}
				ModuleSource source;
				source.Name = name;
				source.Kind = kind;
				source.RelativeRoot = (kind == ModuleKind::Official ? dataDirectory : modDirectory) + name;
				source.RootPath = workingDirectory + source.RelativeRoot;
				seenNames[lowered] = name;
				outSources.push_back(std::move(source));
				return true;
			};

			const int totalModules = g_PresetMan.GetTotalModuleCount();
			const int officialModules = g_PresetMan.GetOfficialModuleCount();
			for (int moduleID = 0; moduleID < totalModules; ++moduleID) {
				const std::string name = g_PresetMan.GetDataModuleName(moduleID);
				const DataModule* dataModule = g_PresetMan.GetDataModule(moduleID);
				if (name.empty() || !dataModule) {
					continue;
				}
				if (dataModule->IsUserdata() || g_PresetMan.IsModuleUserdata(name)) {
					continue; // Generated save/userdata modules are never part of the network manifest.
				}
				const bool official = moduleID < officialModules || IsOfficialModuleName(name);
				if (!official && g_SettingsMan.IsModDisabled(name)) {
					continue;
				}
				if (!IsSafeModuleName(name)) {
					outError = "unsafe module name in PresetMan: " + name;
					return false;
				}
				if (!addSource(name, official ? ModuleKind::Official : ModuleKind::User)) {
					return false;
				}
			}

			// Enabled non-official module directories present on disk (covers freshly synced mods before restart).
			std::vector<std::string> modNames;
			std::error_code ec;
			const fs::path modsRoot = fs::path(workingDirectory + modDirectory);
			bool modsRootExists = false;
			if (ModSync::IsSymlinkOrReparse(modsRoot.generic_string(), modsRootExists)) {
				outError = "Mods directory is a symlink/reparse point or unreadable";
				return false;
			}
			if (modsRootExists) {
				if (!fs::is_directory(modsRoot, ec) || ec) {
					outError = "Mods path is not a directory";
					return false;
				}
				fs::directory_iterator iterator(modsRoot, ec);
				if (ec) {
					outError = "cannot enumerate Mods directory: " + ec.message();
					return false;
				}
				const fs::directory_iterator endIterator;
				while (iterator != endIterator) {
					const fs::directory_entry entry = *iterator;
					iterator.increment(ec);
					if (ec) {
						outError = "cannot enumerate Mods directory: " + ec.message();
						return false;
					}
					bool entryExists = false;
					if (ModSync::IsSymlinkOrReparse(entry.path().generic_string(), entryExists)) {
						outError = "Mods directory contains a symlink/reparse point or unreadable entry";
						return false;
					}
					const fs::file_status status = entry.symlink_status(ec);
					if (ec || fs::is_symlink(status)) {
						outError = "cannot stat Mods directory entry";
						return false;
					}
					if (!fs::is_directory(status)) {
						continue;
					}
					const std::string name = entry.path().filename().generic_string();
					if (name.empty() || name.front() == '.') {
						continue;
					}
					if (name.size() < 4 || name.compare(name.size() - 4, 4, ".rte") != 0) {
						continue;
					}
					if (!IsSafeModuleName(name)) {
						outError = "unsafe module name in Mods directory: " + name;
						return false;
					}
					if (IsOfficialModuleName(name) || g_PresetMan.IsModuleUserdata(name)) {
						continue;
					}
					if (g_SettingsMan.IsModDisabled(name)) {
						continue;
					}
					modNames.push_back(name);
				}
			}
			std::sort(modNames.begin(), modNames.end());
			for (const std::string& name: modNames) {
				if (!addSource(name, ModuleKind::User)) {
					return false;
				}
			}

			std::sort(outSources.begin(), outSources.end(), [](const ModuleSource& left, const ModuleSource& right) {
				if (left.Name != right.Name) {
					return left.Name < right.Name;
				}
				return static_cast<uint8_t>(left.Kind) < static_cast<uint8_t>(right.Kind);
			});
			return true;
		}

		bool ScanModuleDirectory(const std::string& rootPath, const std::string& moduleName, ModuleKind kind, const std::string& relativeRoot, ModuleRecord& outRecord, std::string& outError) {
			const fs::path root(rootPath);
			std::vector<FileMeta> metas;
			if (!CollectFileMetas(root, moduleName, metas, outError)) {
				return false;
			}
			ModuleRecord record;
			record.Name = moduleName;
			record.Kind = kind;
			record.RootRelativePath = relativeRoot;
			record.Files.reserve(metas.size());
			for (const FileMeta& meta: metas) {
				FileRecord file;
				file.Path = meta.Path;
				file.Size = meta.Size;
				file.Mtime = meta.Mtime;
				const fs::path filePath = root / fs::path(meta.Path);
				if (!HashFile(filePath, meta.Size, file.Hash, outError)) {
					return false;
				}
				record.Files.push_back(std::move(file));
			}
			CanonicalizeModule(record);
			outRecord = std::move(record);
			return true;
		}

		bool ScanModuleSource(const ModuleSource& source, ModuleRecord& outRecord, std::string& outError) {
			return ScanModuleDirectory(source.RootPath, source.Name, source.Kind, source.RelativeRoot, outRecord, outError);
		}

		std::string GetCachePath() {
			return System::GetWorkingDirectory() + System::GetUserdataDirectory() + "modmanifest.cache";
		}

		bool LoadCache(const std::string& cachePath, std::vector<ModuleRecord>& outModules, std::string& outError) {
			outModules.clear();
			outError.clear();
			std::error_code ec;
			const uintmax_t fileSize = fs::file_size(fs::path(cachePath), ec);
			if (ec) {
				outError = "cache missing";
				return false;
			}
			if (fileSize > c_MaxCacheFileBytes || fileSize < 16) {
				outError = "cache size invalid";
				return false;
			}
			std::ifstream file(cachePath, std::ios::binary);
			if (!file) {
				outError = "cache unreadable";
				return false;
			}
			std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
			file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			if (static_cast<size_t>(file.gcount()) != bytes.size()) {
				outError = "cache truncated";
				return false;
			}
			size_t offset = 0;
			if (bytes.size() < 4 || std::memcmp(bytes.data(), "CCMC", 4) != 0) {
				outError = "cache magic invalid";
				return false;
			}
			offset = 4;
			uint32_t version = 0;
			uint32_t moduleCount = 0;
			if (!ReadU32LE(offset, bytes, version) || version != c_ManifestVersion || !ReadU32LE(offset, bytes, moduleCount) || moduleCount > c_CacheMaxModules) {
				outError = "cache header invalid";
				return false;
			}
			std::vector<ModuleRecord> modules;
			modules.reserve(moduleCount);
			std::set<std::string> keys;
			for (uint32_t moduleIndex = 0; moduleIndex < moduleCount; ++moduleIndex) {
				uint8_t kindValue = 0;
				uint32_t fileCount = 0;
				ModuleRecord module;
				if (!ReadU8(offset, bytes, kindValue) || kindValue > static_cast<uint8_t>(ModuleKind::User) || !ReadBoundedString(offset, bytes, c_MaxModuleNameBytes, module.Name) || !IsSafeModuleName(module.Name) || !ReadU32LE(offset, bytes, fileCount) || fileCount > c_CacheMaxFilesPerModule) {
					outError = "cache module record invalid";
					return false;
				}
				module.Kind = static_cast<ModuleKind>(kindValue);
				const std::string key = ModuleKey(module.Kind, module.Name);
				if (!keys.insert(key).second) {
					outError = "cache duplicate module";
					return false;
				}
				module.Files.reserve(fileCount);
				for (uint32_t fileIndex = 0; fileIndex < fileCount; ++fileIndex) {
					FileRecord record;
					uint64_t size = 0;
					uint64_t mtime = 0;
					Sha256::Digest hash{};
					if (!ReadBoundedString(offset, bytes, c_MaxRelativePathBytes, record.Path) || !ReadU64LE(offset, bytes, size) || !ReadU64LE(offset, bytes, mtime) || offset + hash.size() > bytes.size()) {
						outError = "cache file record invalid";
						return false;
					}
					record.Size = size;
					record.Mtime = static_cast<int64_t>(mtime);
					std::memcpy(hash.data(), bytes.data() + offset, hash.size());
					offset += hash.size();
					record.Hash = hash;
					module.Files.push_back(std::move(record));
				}
				CanonicalizeModule(module);
				modules.push_back(std::move(module));
			}
			if (offset != bytes.size()) {
				outError = "cache has trailing bytes";
				return false;
			}
			outModules = std::move(modules);
			return true;
		}

		bool SaveCache(const std::string& cachePath, const std::vector<ModuleRecord>& modules, std::string& outError) {
			outError.clear();
			if (modules.size() > c_CacheMaxModules) {
				outError = "cache exceeds max module count";
				return false;
			}
			std::vector<uint8_t> bytes;
			AppendBytes(bytes, "CCMC", 4);
			AppendU32LE(bytes, c_ManifestVersion);
			AppendU32LE(bytes, static_cast<uint32_t>(modules.size()));
			for (const ModuleRecord& module: modules) {
				if (module.Files.size() > c_CacheMaxFilesPerModule) {
					outError = "cache module exceeds limits";
					return false;
				}
				AppendU8(bytes, static_cast<uint8_t>(module.Kind));
				if (!AppendBoundedString(bytes, module.Name)) {
					outError = "cache module name too long";
					return false;
				}
				AppendU32LE(bytes, static_cast<uint32_t>(module.Files.size()));
				for (const FileRecord& file: module.Files) {
					if (!AppendBoundedString(bytes, file.Path)) {
						outError = "cache file path too long";
						return false;
					}
					AppendU64LE(bytes, file.Size);
					AppendU64LE(bytes, static_cast<uint64_t>(file.Mtime));
					AppendBytes(bytes, file.Hash.data(), file.Hash.size());
				}
			}
			if (bytes.size() > c_MaxCacheFileBytes) {
				outError = "cache exceeds size limit";
				return false;
			}
			std::error_code ec;
			const fs::path targetPath(cachePath);
			if (targetPath.has_parent_path()) {
				fs::create_directories(targetPath.parent_path(), ec);
			}
			const uint64_t unique = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
			const fs::path tempPath(cachePath + ".tmp." + std::to_string(unique));
			{
				std::ofstream file(tempPath, std::ios::binary | std::ios::trunc);
				if (!file) {
					outError = "cannot create cache temp file";
					return false;
				}
				file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
				file.flush();
				if (!file) {
					outError = "cannot write cache temp file";
					file.close();
					fs::remove(tempPath, ec);
					return false;
				}
			}
			fs::rename(tempPath, targetPath, ec);
			if (ec) {
				outError = "cache rename failed: " + ec.message();
				std::error_code cleanupError;
				fs::remove(tempPath, cleanupError);
				return false;
			}
			return true;
		}

		bool ComputeActiveManifest(Manifest& outManifest, std::string& outError, bool forceRecompute) {
			outManifest = Manifest{};
			outError.clear();
			std::vector<ModuleSource> sources;
			if (!EnumerateActiveModuleSources(sources, outError)) {
				return false;
			}
			const std::string cachePath = GetCachePath();
			std::vector<ModuleRecord> cachedModules;
			std::string cacheError;
			const bool cacheLoaded = !forceRecompute && LoadCache(cachePath, cachedModules, cacheError);
			bool cacheDirty = forceRecompute || !cacheLoaded;
			if (cacheLoaded) {
				// Mark dirty when the cached module set differs from the active module set.
				if (cachedModules.size() != sources.size()) {
					cacheDirty = true;
				}
				for (const ModuleSource& source: sources) {
					const ModuleRecord* cached = FindCached(cachedModules, source);
					if (!cached) {
						cacheDirty = true;
						break;
					}
				}
			}
			std::vector<ModuleRecord> records;
			records.reserve(sources.size());
			for (const ModuleSource& source: sources) {
				const fs::path root(source.RootPath);
				std::vector<FileMeta> metas;
				std::string error;
				if (!CollectFileMetas(root, source.Name, metas, error)) {
					if (!fs::exists(root)) {
						// Module directory disappeared (e.g. removed enabled mod): skip it, not active.
						cacheDirty = true;
						continue;
					}
					outError = error;
					return false;
				}
				const ModuleRecord* cached = cacheLoaded ? FindCached(cachedModules, source) : nullptr;
				ModuleRecord record;
				record.Name = source.Name;
				record.Kind = source.Kind;
				record.RootRelativePath = source.RelativeRoot;
				const bool reuse = cached != nullptr && CachedMatchesMetas(*cached, metas);
				if (reuse) {
					record.Files = cached->Files;
					CanonicalizeModule(record);
				} else {
					cacheDirty = true;
					record.Files.reserve(metas.size());
					for (const FileMeta& meta: metas) {
						FileRecord file;
						file.Path = meta.Path;
						file.Size = meta.Size;
						file.Mtime = meta.Mtime;
						const fs::path filePath = root / fs::path(meta.Path);
						if (!HashFile(filePath, meta.Size, file.Hash, outError)) {
							return false;
						}
						record.Files.push_back(std::move(file));
					}
					CanonicalizeModule(record);
				}
				records.push_back(std::move(record));
			}
			outManifest = BuildManifest(std::move(records));
			if (cacheDirty) {
				std::string saveError;
				SaveCache(cachePath, outManifest.Modules, saveError);
				// Cache write failures are non-fatal: the freshly computed manifest is still valid.
			}
			return true;
		}

	} // namespace ModManifest

} // namespace RTE
