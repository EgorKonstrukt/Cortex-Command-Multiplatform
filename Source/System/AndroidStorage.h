#pragma once

/// Prepares the writable game directory on Android: extracts bundled Data assets from the APK
/// when their version changed and switches the working directory there.
/// Returns true on success.
bool PrepareAndroidStorage();

/// Acquires the Android WifiManager.MulticastLock used for LAN UDP discovery.
/// Returns true when the lock is held (or already held). Safe no-op returning true on non-Android.
bool AcquireMulticastLock();

/// Releases the Android WifiManager.MulticastLock. Safe to call when not held. No-op on non-Android.
void ReleaseMulticastLock();

/// Returns whether the Android multicast lock is currently held. Always false on non-Android.
bool IsMulticastLockHeld();

#ifndef __ANDROID__
/// Desktop no-op stubs for the Android multicast lock helpers (AndroidStorage.cpp is Android-only).
inline bool AcquireMulticastLock() {
	return true;
}

inline void ReleaseMulticastLock() {}

inline bool IsMulticastLockHeld() {
	return false;
}
#endif
