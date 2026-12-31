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
} // namespace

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

namespace {
	jobject g_MulticastLockObject = nullptr;
	bool g_MulticastLockHeld = false;

	void ClearJniException(JNIEnv* env, const char* context) {
		if (env && env->ExceptionCheck()) {
			__android_log_print(ANDROID_LOG_WARN, c_LogTag, "JNI exception while %s", context);
			env->ExceptionDescribe();
			env->ExceptionClear();
		}
	}
} // namespace

bool AcquireMulticastLock() {
	if (g_MulticastLockHeld && g_MulticastLockObject != nullptr) {
		return true;
	}
	JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
	jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
	if (!env || !activity) {
		return false;
	}

	jclass contextClass = nullptr;
	jclass wifiManagerClass = nullptr;
	jclass multicastLockClass = nullptr;
	jobject wifiServiceName = nullptr;
	jobject wifiManager = nullptr;
	jobject multicastLock = nullptr;
	bool lockAcquired = false;
	bool success = false;
	do {
		contextClass = env->FindClass("android/content/Context");
		if (!contextClass) {
			ClearJniException(env, "finding Context class");
			break;
		}
		const jfieldID wifiServiceField = env->GetStaticFieldID(contextClass, "WIFI_SERVICE", "Ljava/lang/String;");
		if (!wifiServiceField) {
			ClearJniException(env, "finding WIFI_SERVICE field");
			break;
		}
		const jmethodID getSystemService = env->GetMethodID(contextClass, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
		if (!getSystemService) {
			ClearJniException(env, "finding getSystemService method");
			break;
		}
		wifiServiceName = env->GetStaticObjectField(contextClass, wifiServiceField);
		if (!wifiServiceName) {
			ClearJniException(env, "reading WIFI_SERVICE");
			break;
		}
		wifiManager = env->CallObjectMethod(activity, getSystemService, wifiServiceName);
		if (env->ExceptionCheck()) {
			ClearJniException(env, "calling getSystemService");
			wifiManager = nullptr;
			break;
		}
		if (!wifiManager) {
			break;
		}
		wifiManagerClass = env->GetObjectClass(wifiManager);
		if (!wifiManagerClass) {
			ClearJniException(env, "getting WifiManager class");
			break;
		}
		const jmethodID createMulticastLock = env->GetMethodID(wifiManagerClass, "createMulticastLock", "(Ljava/lang/String;)Landroid/net/wifi/WifiManager$MulticastLock;");
		if (!createMulticastLock) {
			ClearJniException(env, "finding createMulticastLock method");
			break;
		}
		jstring lockTag = env->NewStringUTF("CortexCommandLanDiscovery");
		if (!lockTag) {
			ClearJniException(env, "creating multicast lock tag");
			break;
		}
		multicastLock = env->CallObjectMethod(wifiManager, createMulticastLock, lockTag);
		env->DeleteLocalRef(lockTag);
		if (env->ExceptionCheck()) {
			ClearJniException(env, "calling createMulticastLock");
			multicastLock = nullptr;
			break;
		}
		if (!multicastLock) {
			break;
		}
		multicastLockClass = env->FindClass("android/net/wifi/WifiManager$MulticastLock");
		if (!multicastLockClass) {
			ClearJniException(env, "finding MulticastLock class");
			break;
		}
		const jmethodID setReferenceCounted = env->GetMethodID(multicastLockClass, "setReferenceCounted", "(Z)V");
		if (setReferenceCounted) {
			env->CallVoidMethod(multicastLock, setReferenceCounted, JNI_FALSE);
			if (env->ExceptionCheck()) {
				ClearJniException(env, "calling setReferenceCounted");
			}
		} else {
			ClearJniException(env, "finding setReferenceCounted method");
		}
		const jmethodID acquire = env->GetMethodID(multicastLockClass, "acquire", "()V");
		if (!acquire) {
			ClearJniException(env, "finding acquire method");
			break;
		}
		env->CallVoidMethod(multicastLock, acquire);
		if (env->ExceptionCheck()) {
			ClearJniException(env, "calling acquire");
			break;
		}
		lockAcquired = true;
		jobject globalLock = env->NewGlobalRef(multicastLock);
		if (!globalLock) {
			ClearJniException(env, "creating global reference to multicast lock");
			break;
		}
		g_MulticastLockObject = globalLock;
		g_MulticastLockHeld = true;
		success = true;
	} while (false);

	if (!success && lockAcquired && multicastLock && multicastLockClass) {
		const jmethodID release = env->GetMethodID(multicastLockClass, "release", "()V");
		if (release) {
			env->CallVoidMethod(multicastLock, release);
		}
		ClearJniException(env, "releasing partially acquired multicast lock");
	}
	if (multicastLock) {
		env->DeleteLocalRef(multicastLock);
	}
	if (multicastLockClass) {
		env->DeleteLocalRef(multicastLockClass);
	}
	if (wifiManagerClass) {
		env->DeleteLocalRef(wifiManagerClass);
	}
	if (wifiManager) {
		env->DeleteLocalRef(wifiManager);
	}
	if (wifiServiceName) {
		env->DeleteLocalRef(wifiServiceName);
	}
	if (contextClass) {
		env->DeleteLocalRef(contextClass);
	}
	if (!success) {
		__android_log_print(ANDROID_LOG_WARN, c_LogTag, "Failed to acquire WifiManager.MulticastLock");
	}
	return success;
}

void ReleaseMulticastLock() {
	if (g_MulticastLockObject == nullptr && !g_MulticastLockHeld) {
		return;
	}
	JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
	if (env && g_MulticastLockObject) {
		jclass lockClass = env->GetObjectClass(g_MulticastLockObject);
		if (lockClass) {
			const jmethodID release = env->GetMethodID(lockClass, "release", "()V");
			if (release) {
				env->CallVoidMethod(g_MulticastLockObject, release);
			}
			ClearJniException(env, "releasing multicast lock");
			env->DeleteLocalRef(lockClass);
		} else {
			ClearJniException(env, "getting MulticastLock class on release");
		}
		env->DeleteGlobalRef(g_MulticastLockObject);
	}
	g_MulticastLockObject = nullptr;
	g_MulticastLockHeld = false;
}

bool IsMulticastLockHeld() {
	return g_MulticastLockHeld && g_MulticastLockObject != nullptr;
}
#endif
