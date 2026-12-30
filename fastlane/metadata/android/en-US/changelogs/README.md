# Changelogs

The release workflow copies a per-version changelog into the generated F-Droid
repository metadata as `changelogs/<versionCode>.txt`.

- Add `fastlane/metadata/android/en-US/changelogs/<versionCode>.txt` for a
  specific release if you want custom text (maximum 500 characters).
- If that file is missing, the workflow falls back to `default.txt` and
  truncates it to 500 characters.

F-Droid displays this text as "What's new" for the current version.
