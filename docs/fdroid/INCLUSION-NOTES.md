# F-Droid inclusion notes

This document records the status of official F-Droid distribution for Cortex
Command Multiplatform, the former blocker, and the checklist to follow for an
official submission.

## Current status: FMOD blocker removed (card 12)

Plan card 12 replaced the proprietary FMOD audio backend with vendored
open-source **miniaudio 0.11.26** (public domain / MIT-0) and **stb_vorbis 1.25**
(public domain / MIT). The Android APK and Linux release archive no longer
bundle `libfmod*`, `fmod.jar`, or any FMOD headers/binaries; build wiring,
packaging scripts, splash screen, and credits references were removed as well.
License texts are in `Licences/miniaudio.txt` and `Licences/stb_vorbis.txt`.

Official F-Droid inclusion is therefore **no longer blocked by a proprietary
audio dependency**, subject to the F-Droid build recipe/toolchain and the
checklist below (and to the project owner's approval before opening an
`fdroiddata` merge request). Do not claim official availability or add an
official F-Droid badge until the recipe has been accepted upstream.

The project continues to publish its own signed APK to a **self-hosted**
F-Droid binary repository on GitHub Pages (see `fdroid/README.md`). That
repository remains useful for testing and early distribution while the
official F-Droid recipe is prepared.

## What exists now (card 11)

- `.github/workflows/multiplatform-release.yml` has a fail-closed `fdroid` job
  that runs after a successful release and stable tag (prereleases skipped),
  uses a separate `FDROID_REPO_*` signing keystore, and deploys a self-contained
  GitHub Pages Actions artifact (`pages/.nojekyll` + `pages/fdroid/repo/...`)
  using `actions/configure-pages`, `actions/upload-pages-artifact`, and
  `actions/deploy-pages`. It does not create or push a `gh-pages` branch and
  requests `contents: read`, `pages: write`, and `id-token: write` with the
  `github-pages` environment.
- The job is self-contained on `ubuntu-latest` (no Docker): Java 21, Android
  build-tools 36.0.0, Python 3.12, and pinned `fdroidserver==2.4.6` installed
  into a temporary virtualenv under `$RUNNER_TEMP`. It runs
  `fdroid update --verbose --delete-unknown --rename-apks` in a temporary
  working directory, verifies `index.xml`, `index.jar`, `index-v1.json`,
  `index-v1.jar`, `index-v2.json`, `entry.json`, `entry.jar`,
  `jarsigner -verify`, and the package/version/hash/signer/metadata via
  `.github/scripts/verify_fdroid_repo.py`, then uploads and deploys the Pages
  artifact. `fdroidserver 2.4.6` signs the legacy `index.jar` and
  `index-v1.jar` with SHA-1. `jarsigner -verify` must exit 0 and must not
  report an unsigned jar; `entry.jar` must report `jar verified.` Known benign
  warnings from the self-signed repository key (invalid certificate chain,
  self-signed signer, missing timestamp, expiring signer certificates), POSIX
  file permission/symlink attributes, and `internal inconsistencies` /
  `JarInputStream` notices are tolerated, and the OpenJDK 21 weak-algorithm
  notice is additionally accepted only for those two legacy archives; any
  other warning or error fails the job.
- Each release publishes a **fresh single-release repository** containing only
  the current stable release. There is no `archive_url`/`archive_older` or
  `ArchivePolicy`, and no archive endpoint; older APKs remain GitHub Release
  assets. This also avoids the fdroidserver 2.4.6 archive-icon crash.
- A preflight size guard runs before generation/deploy and fails closed if the
  APK exceeds 900 MiB or the projected/final Pages artifact exceeds 950 MiB,
  printing both sizes and the GitHub Pages ~1 GiB limit rationale.
- `fdroid/config.yml` configures the repo (`repo_url` ending `/repo`), fixed
  `repo_keyalias: fdroidrepo`, `{env: ...}` secret placeholders, and no archive
  keys.
- `fdroid/metadata/com.cortexcommand.android.yml.in` is a binary-repository
  metadata template with **no `Builds:`** section. It pins
  `AllowedAPKSigningKeys` to the release APK certificate SHA-256 and sets
  `AutoUpdateMode: None`, `UpdateCheckMode: None`,
  `CurrentVersion`/`CurrentVersionCode` placeholders, and
  `MaintainerNotes` reflecting the miniaudio/stb_vorbis backend. Its header
  comments contain no placeholder tokens, so rendered comments never show
  substituted version/signer values.
- `fastlane/metadata/android/en-US/` contains `title.txt`,
  `short_description.txt` (<=80 characters), `full_description.txt` (<=4000
  characters), a changelog fallback under `changelogs/`, and the store images:
  `images/icon.png` (512x512 PNG), `images/featureGraphic.png` (1024x500 PNG),
  and `images/phoneScreenshots/1.png`..`4.png` (1280x720 desktop captures).
  Optional follow-up: on-device Android screenshots and a `ru-RU/` locale.

## Inclusion checklist after card 12 (FMOD removed)

Card 12 has removed FMOD and vendored miniaudio + stb_vorbis; the remaining
steps for an official submission are:

1. **FOSS dependencies audit:** confirm every bundled native library and
   Java dependency is FOSS-compatible and present in source or a reproducible
   build; miniaudio/stb_vorbis licenses are in `Licences/` and no proprietary
   audio artifacts are present in the APK or Linux tar.
2. **Source build recipe (`Builds:`):** add `Builds:` entries to the F-Droid
   metadata (or a separate fdroiddata metadata file) with `RepoType: git`,
   the source repository, and the build steps for the Android APK. The build
   must run in the F-Droid build server environment (Debian-based) using only
   packaged/available tools.
3. **Linux-compatible toolchain build:** the recipe must build SDL3 and the
   game with the pinned NDK/CMake/Meson versions on F-Droid's Linux builder,
   producing `arm64-v8a` and `x86_64` APKs with the `Data/` assets packaged
   as expected by `AndroidStorage`. Verify there are no Windows-only or
   network-dependent build steps.
4. **Version code and name story:** `versionCode` is derived from
   `git rev-list --count HEAD` and must be a positive, strictly increasing
   integer (never reuse or decrease a version code; avoid history rewrites
   that lower the commit count). `versionName` comes from the release tag
   (`vX.Y.Z` -> `X.Y.Z`) or `Source/System/GameVersion.h`. Update the
   `Builds:` `versionCode`/`versionName` fields (or the update-check
   configuration) so official F-Droid can reproduce each release.
5. **Metadata and fastlane:** keep `fastlane/metadata/android/en-US/` (and
   optional `ru-RU/`) up to date; `fdroiddata` consumes the same layout. Move
   the metadata template from `fdroid/metadata/` into the official metadata
   with `Builds:` and `AllowedAPKSigningKeys`; note the license expression
   `AGPL-3.0-only WITH GPL-3.0-linking-exception` - if `fdroid lint` rejects
   the exception expression, use the documented fallback `AGPL-3.0-only` and
   record the decision.
6. **F-Droid lint and build:** run `fdroid lint` and a local
   `fdroid build`/reproducible build check against the recipe; fix warnings
   (e.g. `Summary` length, `Description` length, category names, metadata
   fields) and verify the built APK's signer/version match the release
   artifacts.
7. **No self-hosted-only assumptions:** ensure the source build does not
   depend on the `FDROID_REPO_*` secrets or the GitHub Pages Actions
   deployment.
8. **Submit official F-Droid MR:** only after the checklist passes and the
   project owner approves the submission.

## GitHub Pages requirements and limits

- GitHub Pages must be configured with **Settings -> Pages -> Build and
  deployment -> Source: GitHub Actions** (no `gh-pages` branch). The workflow
  uploads a self-contained artifact containing `.nojekyll` at the root and
  `fdroid/repo/...` only; `config.yml`, metadata, and the keystore are kept in
  `$RUNNER_TEMP` and are never published.
- `.nojekyll` is required so GitHub Pages serves the repository files
  verbatim (no Jekyll processing).
- GitHub Pages has an approximately 1 GiB site size limit, and GitHub rejects
  individual git-tracked files over 100 MB. The current Android APK is about
  488 MB, so committing it to `gh-pages` is not possible; the Pages Actions
  artifact upload avoids the git file limit. The workflow preflight fails
  closed if the APK exceeds 900 MiB or the projected/final site exceeds
  950 MiB, printing the sizes.
- Each release replaces the site with a fresh single-release repository
  (current stable APK only, no archive endpoint). Older releases remain
  available as GitHub Release assets. There is no `ArchivePolicy` /
  `archive_url` / `archive_older` growth configuration.
- The `fdroid` job uses the `github-pages` concurrency group
  (`cancel-in-progress: false`) and deploys through
  `actions/deploy-pages@v4`; it performs no git commit, git push, or
  force-push. If Pages is not configured for GitHub Actions or the deployment
  is rejected, the job fails closed.
- Prerelease tags (`vX.Y.Z-alpha.N`, `-beta.N`, `-rc.N`, `-rc1`, `-RC.1`, ...)
  skip the F-Droid publication step with a notice; only stable `vX.Y.Z` tags
  update the public repository.
- Required repository secrets (fail-closed): `FDROID_REPO_KEYSTORE_BASE64`,
  `FDROID_REPO_KEYSTORE_PASSWORD`, `FDROID_REPO_KEY_PASSWORD`. The alias is
  fixed to `fdroidrepo` in `fdroid/config.yml`; the repository signing key is
  separate from the Android app signing key. At run time the keystore is
  decoded with `umask 077` to `$RUNNER_TEMP/fdroid-repo.keystore` (`chmod
  600`), never copied into the workspace or `pages/`, and deleted in an
  `if: always()` step.
- The repo URL in `fdroid/config.yml` must match the actual GitHub Pages URL
  (`https://egorkonstrukt.github.io/Cortex-Command-Multiplatform/fdroid/repo`);
  the project owner must confirm it after enabling Pages with the GitHub
  Actions source.
- If the `fdroid` job fails after the release was published, re-run the failed
  jobs from the same workflow run (for example `gh run rerun <run-id>
  --failed`) after fixing the issue; there is no independent republish
  workflow, and a new dispatch/tag cannot overwrite an existing release.
