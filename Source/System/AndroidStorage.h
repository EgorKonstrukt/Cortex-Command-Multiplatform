#pragma once

/// Prepares the writable game directory on Android: extracts bundled Data assets from the APK
/// when their version changed and switches the working directory there.
/// Returns true on success.
bool PrepareAndroidStorage();

/// Acquires the Android WifiManager.MulticastLock used for LAN UDP discovery.
/// Idempotent: returns true when the lock is already held (or acquired now); returns false on Android
/// if acquisition fails. Safe no-op returning true on non-Android. MultiplayerMan is the single owner
/// of acquisition/release lifetime (single refcounted reason-flag helper there); do not call directly
/// from gameplay/menu code.
bool AcquireMulticastLock();

/// Releases the Android WifiManager.MulticastLock. Idempotent and safe to call when not held.
/// No-op on non-Android.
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
