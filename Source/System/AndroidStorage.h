#pragma once

/// Prepares the writable game directory on Android: extracts bundled Data assets from the APK
/// when their version changed and switches the working directory there.
/// Returns true on success.
bool PrepareAndroidStorage();
