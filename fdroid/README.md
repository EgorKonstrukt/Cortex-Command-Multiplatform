# Self-hosted F-Droid repository

This directory holds the source configuration and metadata template used by the
`fdroid` job in `.github/workflows/multiplatform-release.yml`. After every
stable `vX.Y.Z` release (prerelease tags `-alpha`, `-beta`, `-rc`, `-rc1`,
`-RC.1`, ... are skipped), the job runs pinned `fdroidserver==2.4.6` from a
temporary virtualenv on the Ubuntu runner, verifies the generated index files,
and deploys a self-contained GitHub Pages artifact with GitHub Actions. It does
not create or push a `gh-pages` branch.

## Repository URL

Add this URL in an F-Droid-compatible client:

```text
https://egorkonstrukt.github.io/Cortex-Command-Multiplatform/fdroid/repo
```

Each release publishes a **fresh single-release repository** containing only
that stable release. There is no archive repository or `archive_url`: older
APKs remain available as GitHub Release assets, not in the Pages site. The
repository URL assumes the GitHub Pages site root is the Pages artifact and
that the F-Droid repository lives under `fdroid/repo/`. If the Pages URL
differs, update `repo_url` in `fdroid/config.yml` before the next release.

## GitHub Pages setup

Enable GitHub Pages for this repository:

1. Open the repository **Settings -> Pages**.
2. Under **Build and deployment -> Source**, select **GitHub Actions** (not
   "Deploy from a branch"). No `gh-pages` branch is created or required.
3. Confirm the resulting site URL matches
   `https://egorkonstrukt.github.io/Cortex-Command-Multiplatform/` (and thus
   the repository URL above).

The deployed artifact contains `.nojekyll` at its root and
`fdroid/repo/...` (index files, APKs, icons). `config.yml`, metadata files, and
the signing keystore are never included in the published artifact. `.nojekyll`
disables Jekyll processing so the F-Droid files are served verbatim. The job
fails if the Pages source is not configured for GitHub Actions.

## Adding the repository in F-Droid

1. Open the F-Droid client on Android.
2. Go to **Settings -> Repositories**.
3. Tap **Add repository** (or the `+` button).
4. Paste the repository URL above and confirm.
5. Enable the repository and refresh the app list. `Cortex Command
   Multiplatform` (`com.cortexcommand.android`) should appear with the latest
   stable release.

## Important disclaimer

**This is not official F-Droid.** The proprietary FMOD blocker was removed in
plan card 12: the APK and Linux tar now use vendored open-source miniaudio
(public domain / MIT-0) and stb_vorbis (public domain / MIT) and ship no
`libfmod*`, `fmod.jar`, or other FMOD binaries. Official F-Droid inclusion is
no longer blocked by proprietary audio, but it still requires a source build
recipe and upstream acceptance; do not submit to `fdroiddata` or claim official
availability without the project owner's approval. See
`docs/fdroid/INCLUSION-NOTES.md`.

## Size limits and preflight guard

The Android APK is about 488 MB, which exceeds GitHub's 100 MB file limit, so
the repository cannot be committed to a git branch such as `gh-pages`. The
workflow instead uploads a GitHub Pages Actions artifact, which has no git file
limit and is subject to the GitHub Pages site limit of approximately 1 GiB.

A preflight step runs before generation and deployment and fails closed when
the APK exceeds 900 MiB or the projected/final Pages artifact exceeds 950 MiB,
printing the APK and site sizes. Because each run replaces the site with a
fresh single-release repository, the deployed size does not grow with older
APKs (up to the 1 GiB site limit).

## CI secrets and prerequisites

The `fdroid` job fails closed unless all of these GitHub repository secrets are
set:

| Secret | Purpose |
|---|---|
| `FDROID_REPO_KEYSTORE_BASE64` | Base64-encoded F-Droid repository signing keystore (`*.keystore`) |
| `FDROID_REPO_KEYSTORE_PASSWORD` | Keystore password |
| `FDROID_REPO_KEY_PASSWORD` | Key password for the `fdroidrepo` alias |

The repository signing key is **separate** from the Android app signing key
(`ANDROID_KEYSTORE_*`) and must never be committed or reused for app signing.
The keystore alias is fixed to `fdroidrepo` in `fdroid/config.yml`.

To prepare the repository keystore once, offline:

```bash
keytool -genkeypair -v \
  -keystore fdroid-repo.keystore \
  -alias fdroidrepo \
  -keyalg RSA -keysize 4096 -validity 10000 \
  -storepass '<store-password>' -keypass '<key-password>' \
  -dname "CN=Cortex Command Multiplatform F-Droid Repo"
base64 -w0 fdroid-repo.keystore > fdroid-repo.keystore.b64
```

Then add the base64 file contents as `FDROID_REPO_KEYSTORE_BASE64` and the two
passwords as the other two secrets. Delete the local keystore and base64 file
after uploading the secrets; back them up securely outside the repository.

At run time the workflow decodes the keystore with `umask 077` to
`$RUNNER_TEMP/fdroid-repo.keystore` (`chmod 600`), passes its absolute path to
`fdroid update` through `FDROID_REPO_KEYSTORE_PATH`, never copies it into the
workspace or `pages/`, and deletes it in an `if: always()` step.

## Prerelease policy

Only stable `vX.Y.Z` tags update the public repository. Prerelease tags whose
version ends in a case-insensitive `-alpha`, `-beta`, or `-rc` suffix with an
optional numeric part (for example `-alpha`, `-beta.2`, `-rc`, `-rc1`,
`-RC.1`) still produce GitHub release assets, but the `fdroid` job skips
publication with a notice and exits successfully. This keeps the repository's
`versionCode` sequence monotonic and avoids advertising release candidates as
stable.

## Generated repository verification

The `fdroid` job is self-contained on `ubuntu-latest`: Java 21, Android
build-tools 36.0.0 (`apksigner`, `aapt2`, `aapt`, `zipalign`), Python 3.12, and
`fdroidserver==2.4.6` installed into a temporary virtualenv under
`$RUNNER_TEMP` (no Docker image). It does not trust `fdroid update`'s exit code
alone. After `fdroid update --verbose --delete-unknown --rename-apks` it:

- copies the generated repository into the Pages artifact (`pages/.nojekyll`
  and `pages/fdroid/repo/` only) and checks the final size and that no keystore
  or secret files are present; `repo/status/` (the `update.json`/`running.json`
  progress files written by `fdroidserver` with runner-local paths and
  timestamps) is removed before copying and is never published;
  `verify_fdroid_repo.py` fails if `repo/status` is present in either the
  working repository or the published tree;
- runs `jarsigner -verify` on `pages/fdroid/repo/index.jar`,
  `pages/fdroid/repo/index-v1.jar`, and `pages/fdroid/repo/entry.jar`; every
  command must exit 0 and must not report an unsigned jar. `entry.jar` must
  explicitly report `jar verified.`; its benign warnings from the self-signed
  repository key (invalid certificate chain, self-signed signer, no timestamp,
  signer certificates expiring) and POSIX file permission/symlink attributes
  plus the `internal inconsistencies`/`JarInputStream` notices are expected
  and ignored. `fdroidserver 2.4.6` signs the legacy `index.jar` and
  `index-v1.jar` with SHA-1, so OpenJDK 21 prints the known upstream notice
  `will be treated as unsigned, because it is signed with a weak algorithm`
  and `Re-run jarsigner with the -verbose option for more details.` while
  exiting 0; that legacy notice is expected and accepted for those two
  archives only (F-Droid clients use `index-v2` and `entry.jar`). Any
  unsigned jar, error, or unexpected warning fails the job;
- runs `.github/scripts/verify_fdroid_repo.py --repo-dir <work> --pages-root
  pages` to check the `.nojekyll` root, the Pages layout (only `.nojekyll` and
  `fdroid/repo/`, no symlinks, no `.keystore`/`.jks`/`.p12`/... or secret
  files), the required index files, JAR signature entries and JAR payloads
  against loose `index-v1.json`/`entry.json`, JSON object roots, that
  `repo/status` is absent from the work and published repository, that
  `com.cortexcommand.android` appears with the expected
  `versionCode`/`versionName`/`apkName`/hash/size/signer in `index-v1.json`,
  `index-v2.json`, and `entry.json`, that `index-v1.json`
  `suggestedVersionCode` is present and equals the expected version code, that
  `index-v2.json` `preferredSigner` and manifest signer match the release
  certificate, that `index.xml` lists the package, that metadata
  `AllowedAPKSigningKeys` (parsed as the actual list, not comments) pins the
  normalized signing key with no unresolved `@@...@@` placeholders and no
  `ArchivePolicy`, and that `fdroid/config.yml` uses `{env: ...}` placeholders
  with no archive settings;
- fails the job (no upload/deploy) on any mismatch.

## Retry and recovery

If the `fdroid` job fails after the GitHub release was already published, fix
the issue and re-run the failed jobs from the **same** workflow run (for
example `gh run rerun <run-id> --failed`). The `release` job is already
successful and is not re-run; the `fdroid` job still enforces all fail-closed
checks (secrets, size guard, signer, verification). There is no separate
automated republish workflow: a new dispatch or tag cannot update an existing
release (the `release` job refuses an existing release or mismatched tag), so a
code/keystore fix that also changes artifacts requires a new patch release. Do
not delete or move published tags/releases.

## Local validation

A local dry-run can use a throwaway repository keystore and a local APK in a
temporary directory:

```bash
python3 -m venv /tmp/fdroid-venv
/tmp/fdroid-venv/bin/python -m pip install "fdroidserver==2.4.6"
export FDROID_REPO_KEYSTORE_PATH=/tmp/fdroid-test.keystore
export FDROID_REPO_KEYSTORE_PASSWORD='...'
export FDROID_REPO_KEY_PASSWORD='...'
# stage config.yml, metadata/, repo/<package>_<versionCode>.apk in a temp dir,
# run: fdroid update --verbose --delete-unknown --rename-apks
# assemble pages/.nojekyll + pages/fdroid/repo/ and run:
#   python3 .github/scripts/verify_fdroid_repo.py --repo-dir <work> \
#     --pages-root pages --package com.cortexcommand.android \
#     --version-code <code> --version-name <version> \
#     --signer-sha256 <signer> --apk <apk>
```

Never place a real keystore in the repository or in `pages/`.

## Files

- `config.yml` - fdroidserver repository configuration with `{env: ...}` secret
  placeholders, `repo_keyalias: fdroidrepo`, `repo_url` ending `/repo`, and no
  archive settings (fresh single-release repository per release).
- `metadata/com.cortexcommand.android.yml.in` - metadata template rendered with
  the release version, version code, and APK signing key fingerprint; comments
  deliberately contain no placeholder tokens.
- `fastlane/metadata/android/en-US/` - localized title, short/full
  description, changelog fallback, and image directories copied into the
  generated repository metadata.
