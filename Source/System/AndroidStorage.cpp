#include "AndroidStorage.h"

#ifdef __ANDROID__
#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/log.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
	constexpr const char* c_LogTag = "CortexCommand";

	void LogInfo(const std::string& message) { __android_log_print(ANDROID_LOG_INFO, c_LogTag, "%s", message.c_str()); }

	AAssetManager* GetAssetManager() {
		JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
		jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
		if (!env || !activity) {
			return nullptr;
		}
		jclass activityClass = env->GetObjectClass(activity);
		jmethodID getAssets = env->GetMethodID(activityClass, "getAssets", "()Landroid/content/res/AssetManager;");
		if (env->ExceptionCheck()) {
			env->ExceptionDescribe();
			env->ExceptionClear();
		}
		jobject javaAssetManager = getAssets ? env->CallObjectMethod(activity, getAssets) : nullptr;
		if (env->ExceptionCheck()) {
			env->ExceptionDescribe();
			env->ExceptionClear();
			javaAssetManager = nullptr;
		}
		AAssetManager* assetManager = javaAssetManager ? AAssetManager_fromJava(env, javaAssetManager) : nullptr;
		if (javaAssetManager) {
			env->DeleteLocalRef(javaAssetManager);
		}
		if (activityClass) {
			env->DeleteLocalRef(activityClass);
		}
		return assetManager;
	}

	bool ReadAssetText(AAssetManager* assetManager, const char* assetPath, std::string& out) {
		AAsset* asset = AAssetManager_open(assetManager, assetPath, AASSET_MODE_BUFFER);
		if (!asset) {
			return false;
		}
		const off64_t size = AAsset_getLength64(asset);
		out.resize(size > 0 ? static_cast<size_t>(size) : 0);
		size_t total = 0;
		while (total < out.size()) {
			const int got = AAsset_read(asset, out.data() + total, static_cast<size_t>(out.size() - total));
			if (got <= 0) {
				break;
			}
			total += static_cast<size_t>(got);
		}
		AAsset_close(asset);
		out.resize(total);
		return true;
	}
}

bool PrepareAndroidStorage() {
	char* prefPath = SDL_GetPrefPath("Data Realms", "CortexCommand");
	if (!prefPath) {
		__android_log_print(ANDROID_LOG_ERROR, c_LogTag, "SDL_GetPrefPath failed: %s", SDL_GetError());
		return false;
	}
	const std::filesystem::path root(prefPath);
	SDL_free(prefPath);

	std::error_code ec;
	std::filesystem::create_directories(root, ec);

	AAssetManager* assetManager = GetAssetManager();

	std::string manifest;
	const bool haveManifest = assetManager && ReadAssetText(assetManager, "asset_manifest.txt", manifest);
	std::string version;
	std::vector<std::string> files;
	if (haveManifest) {
		size_t pos = 0;
		while (pos < manifest.size()) {
			size_t newline = manifest.find('\n', pos);
			if (newline == std::string::npos) {
				newline = manifest.size();
			}
			std::string line = manifest.substr(pos, newline - pos);
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			if (line.rfind("version ", 0) == 0) {
				version = line.substr(8);
			} else if (!line.empty()) {
				files.push_back(line);
			}
			pos = newline + 1;
		}
	} else {
		__android_log_print(ANDROID_LOG_ERROR, c_LogTag, "asset_manifest.txt missing from APK assets");
	}

	bool upToDate = false;
	if (!version.empty()) {
		std::ifstream marker(root / ".data_version");
		std::string extractedVersion;
		std::getline(marker, extractedVersion);
		upToDate = (extractedVersion == version) && std::filesystem::exists(root / "Data");
	}

	if (!upToDate && !files.empty() && assetManager) {
		LogInfo("Extracting game data (" + std::to_string(files.size()) + " files)...");
		std::vector<char> buffer(256 * 1024);
		size_t extracted = 0;
		size_t failed = 0;
		for (const std::string& relativePath: files) {
			// Always read the packed APK asset, never the already extracted file in internal storage.
			AAsset* asset = AAssetManager_open(assetManager, relativePath.c_str(), AASSET_MODE_STREAMING);
			if (!asset) {
				failed++;
				__android_log_print(ANDROID_LOG_WARN, c_LogTag, "Missing asset: %s", relativePath.c_str());
				continue;
			}
			const std::filesystem::path outputPath = root / relativePath;
			std::filesystem::create_directories(outputPath.parent_path(), ec);
			std::ofstream output(outputPath, std::ios::binary | std::ios::trunc);
			if (!output) {
				failed++;
				AAsset_close(asset);
				continue;
			}
			while (true) {
				const int got = AAsset_read(asset, buffer.data(), buffer.size());
				if (got <= 0) {
					break;
				}
				output.write(buffer.data(), got);
				if (!output) {
					break;
				}
			}
			output.close();
			AAsset_close(asset);
			extracted++;
			if ((extracted % 1000) == 0) {
				LogInfo("Extracted " + std::to_string(extracted) + "/" + std::to_string(files.size()));
			}
		}
		LogInfo("Extraction finished: " + std::to_string(extracted) + " ok, " + std::to_string(failed) + " failed");
		if (!version.empty() && failed == 0) {
			std::ofstream marker(root / ".data_version", std::ios::trunc);
			marker << version << "\n";
		}
	}

	std::filesystem::current_path(root, ec);
	if (ec) {
		__android_log_print(ANDROID_LOG_ERROR, c_LogTag, "Failed to switch working directory: %s", ec.message().c_str());
	}
	LogInfo("Working directory: " + std::filesystem::current_path().generic_string());
	return true;
}
#endif
