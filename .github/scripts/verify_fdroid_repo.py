#!/usr/bin/env python3
"""Verify a generated self-hosted F-Droid binary repository.

This script uses only the Python standard library so it can run on a stock
GitHub Actions runner without installing extra packages. It validates the
repository after `fdroid update --verbose --delete-unknown --rename-apks`:
required index files, signed JAR payloads, index-v1/index-v2/entry metadata,
APK name/hash, release signer pinning, rendered metadata placeholders,
single-release config (no archive), and the GitHub Pages artifact layout
(`.nojekyll` at the Pages root and only `fdroid/repo/` published).

Exit status is 0 only when every check passes.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
import zipfile
from pathlib import Path

REQUIRED_INDEX_FILES = (
    "index.xml",
    "index.jar",
    "index-v1.json",
    "index-v1.jar",
    "index-v2.json",
    "entry.json",
    "entry.jar",
)

JAR_PAYLOADS = {
    "index.jar": "index.xml",
    "index-v1.jar": "index-v1.json",
    "entry.jar": "entry.json",
}

FORBIDDEN_SECRET_SUFFIXES = (
    ".keystore",
    ".jks",
    ".p12",
    ".pfx",
    ".pem",
    ".key",
    ".b64",
)
FORBIDDEN_SECRET_NAME_PARTS = ("keystore", "secret")


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def normalize_sha256(value) -> str:
    if value is None:
        return ""
    text = str(value).strip()
    if text.lower().startswith("sha256:"):
        text = text.split(":", 1)[1]
    return text.replace(":", "").strip().lower()


def as_int(value):
    try:
        return int(str(value).strip())
    except (TypeError, ValueError):
        return None


def yaml_scalar(text: str, key: str):
    match = re.search(rf"(?m)^\s*{re.escape(key)}:\s*(.+?)\s*$", text)
    if not match:
        return None
    return match.group(1).strip().strip('"').strip("'")


def parse_allowed_signing_keys(text: str) -> list[str]:
    """Parse the actual AllowedAPKSigningKeys YAML block or inline list.

    Comments and other metadata fields are ignored, so a signer fingerprint
    that only appears in a comment is not accepted.
    """
    lines = text.splitlines()
    for index, line in enumerate(lines):
        match = re.match(r"^AllowedAPKSigningKeys:\s*(.*)$", line)
        if not match:
            continue
        rest = match.group(1).strip()
        values: list[str] = []
        if rest:
            if rest.startswith("[") and rest.endswith("]"):
                rest = rest[1:-1]
            for part in rest.split(","):
                value = part.strip().strip('"').strip("'").strip()
                if value:
                    values.append(value)
            return values
        for follow in lines[index + 1:]:
            stripped = follow.strip()
            if not stripped or stripped.startswith("#"):
                continue
            item = re.match(r"^-\s*(.+?)\s*$", stripped)
            if item:
                value = item.group(1).strip().strip('"').strip("'").strip()
                if value:
                    values.append(value)
                continue
            break
        return values
    return []


class Checker:
    def __init__(self):
        self.errors = []
        self.passed = 0

    def ok(self, message: str) -> None:
        self.passed += 1
        print(f"[ok] {message}")

    def fail(self, message: str) -> None:
        self.errors.append(message)
        print(f"[FAIL] {message}", file=sys.stderr)

    def check(self, condition, ok_message: str, fail_message: str) -> bool:
        if condition:
            self.ok(ok_message)
            return True
        self.fail(fail_message)
        return False


def load_json_object(path: Path, checker: Checker, label: str):
    try:
        with path.open("r", encoding="utf-8") as handle:
            value = json.load(handle)
    except (OSError, ValueError) as exc:
        checker.fail(f"{label} is not valid JSON: {exc}")
        return None
    if not isinstance(value, dict):
        checker.fail(
            f"{label} root must be a JSON object, got {type(value).__name__}"
        )
        return None
    checker.ok(f"{label} parses as a JSON object")
    return value


def verify_config(repo_dir: Path, checker: Checker) -> None:
    config_path = repo_dir / "config.yml"
    if not checker.check(
        config_path.is_file(),
        "fdroid config.yml exists",
        f"Missing fdroid config: {config_path}",
    ):
        return
    text = config_path.read_text(encoding="utf-8")
    repo_url = yaml_scalar(text, "repo_url") or ""
    checker.check(
        repo_url.endswith("/repo"),
        f"repo_url ends with /repo ({repo_url})",
        f"repo_url must end with /repo (got {repo_url!r})",
    )
    archive_url = yaml_scalar(text, "archive_url") or ""
    archive_older = yaml_scalar(text, "archive_older") or ""
    checker.check(
        archive_url == "",
        "config.yml has no archive_url (fresh single-release repository)",
        f"config.yml must not define archive_url (fresh single-release repository), got {archive_url!r}",
    )
    checker.check(
        archive_older == "",
        "config.yml has no archive_older (fresh single-release repository)",
        f"config.yml must not define archive_older (fresh single-release repository), got {archive_older!r}",
    )
    checker.check(
        yaml_scalar(text, "repo_keyalias") == "fdroidrepo",
        "repo_keyalias is fdroidrepo",
        "repo_keyalias must be fdroidrepo",
    )
    for key, env_name in (
        ("keystore", "FDROID_REPO_KEYSTORE_PATH"),
        ("keystorepass", "FDROID_REPO_KEYSTORE_PASSWORD"),
        ("keypass", "FDROID_REPO_KEY_PASSWORD"),
    ):
        value = yaml_scalar(text, key) or ""
        expected = f"{{env: {env_name}}}"
        checker.check(
            value.replace(" ", "") == expected.replace(" ", ""),
            f"{key} uses {expected}",
            f"{key} must use {expected} (got {value!r})",
        )
    checker.check(
        yaml_scalar(text, "make_current_version_link") == "false",
        "make_current_version_link is false",
        "make_current_version_link must be false",
    )


def verify_metadata(metadata_path: Path, version_name: str, version_code: int,
                    expected_signer: str, checker: Checker) -> None:
    if not checker.check(
        metadata_path.is_file(),
        f"metadata exists: {metadata_path}",
        f"Missing rendered metadata: {metadata_path}",
    ):
        return
    text = metadata_path.read_text(encoding="utf-8")
    checker.check(
        "@@" not in text,
        "metadata has no unresolved @@ placeholders",
        "metadata still contains unresolved @@ placeholders",
    )
    allowed_keys = parse_allowed_signing_keys(text)
    normalized_keys = {normalize_sha256(value) for value in allowed_keys}
    checker.check(
        len(allowed_keys) > 0,
        "metadata AllowedAPKSigningKeys is a non-empty list",
        "metadata AllowedAPKSigningKeys is missing or empty",
    )
    checker.check(
        expected_signer in normalized_keys,
        "metadata AllowedAPKSigningKeys list pins the release APK signing key",
        "metadata AllowedAPKSigningKeys list does not contain the expected release APK signing key SHA-256",
    )
    checker.check(
        re.search(
            rf"(?m)^CurrentVersion:\s*[\"']?{re.escape(version_name)}[\"']?\s*$",
            text,
        )
        is not None,
        f"metadata CurrentVersion is {version_name}",
        f"metadata CurrentVersion is not {version_name}",
    )
    checker.check(
        re.search(
            rf"(?m)^CurrentVersionCode:\s*{version_code}\s*$",
            text,
        )
        is not None,
        f"metadata CurrentVersionCode is {version_code}",
        f"metadata CurrentVersionCode is not {version_code}",
    )
    checker.check(
        re.search(r"(?m)^ArchivePolicy:\s*\S", text) is None,
        "metadata has no ArchivePolicy (fresh single-release repository)",
        "metadata must not declare ArchivePolicy (fresh single-release repository)",
    )


def verify_index_files(repo_data_dir: Path, package: str, version_name: str,
                       version_code: int, expected_signer: str,
                       source_apk: Path | None, checker: Checker) -> None:
    repodir = repo_data_dir
    for name in REQUIRED_INDEX_FILES:
        path = repodir / name
        checker.check(
            path.is_file() and path.stat().st_size > 0,
            f"required repository file present and non-empty: repo/{name}",
            f"Missing or empty required repository file: {path}",
        )

    index_xml = repodir / "index.xml"
    if index_xml.is_file():
        xml_text = index_xml.read_text(encoding="utf-8", errors="replace")
        checker.check(
            package in xml_text,
            "index.xml lists the package",
            f"index.xml does not list {package}",
        )
        checker.check(
            str(version_code) in xml_text,
            "index.xml contains the expected versionCode",
            f"index.xml does not contain versionCode {version_code}",
        )

    # Signed JAR payload and signature entry checks (jarsigner runs separately).
    jar_json_payloads = {}
    for jar_name, payload in JAR_PAYLOADS.items():
        jar_path = repodir / jar_name
        if not jar_path.is_file() or jar_path.stat().st_size == 0:
            continue
        try:
            with zipfile.ZipFile(jar_path) as archive:
                names = archive.namelist()
                has_payload = checker.check(
                    payload in names,
                    f"{jar_name} contains {payload}",
                    f"{jar_name} does not contain {payload}",
                )
                has_sf = any(
                    n.startswith("META-INF/") and n.upper().endswith(".SF")
                    for n in names
                )
                has_block = any(
                    n.startswith("META-INF/")
                    and n.rsplit(".", 1)[-1].upper() in {"RSA", "DSA", "EC"}
                    for n in names
                )
                checker.check(
                    has_sf and has_block,
                    f"{jar_name} contains JAR signature entries",
                    f"{jar_name} is missing JAR signature entries",
                )
                if has_payload and payload.endswith(".json"):
                    raw_payload = archive.read(payload)
                    try:
                        jar_json_payloads[payload] = json.loads(
                            raw_payload.decode("utf-8")
                        )
                    except (UnicodeDecodeError, ValueError) as exc:
                        checker.fail(
                            f"{jar_name} payload {payload} is not valid JSON: {exc}"
                        )
        except (zipfile.BadZipFile, OSError) as exc:
            checker.fail(f"{jar_name} is not a valid JAR/ZIP: {exc}")

    v1_path = repodir / "index-v1.json"
    v2_path = repodir / "index-v2.json"
    entry_path = repodir / "entry.json"

    v1 = load_json_object(v1_path, checker, "index-v1.json") if v1_path.is_file() else None
    v2 = load_json_object(v2_path, checker, "index-v2.json") if v2_path.is_file() else None
    entry = load_json_object(entry_path, checker, "entry.json") if entry_path.is_file() else None

    if "index-v1.json" in jar_json_payloads and v1 is not None:
        checker.check(
            jar_json_payloads["index-v1.json"] == v1,
            "index-v1.jar payload matches loose index-v1.json",
            "index-v1.jar payload does not match loose index-v1.json",
        )
    if "entry.json" in jar_json_payloads and entry is not None:
        checker.check(
            jar_json_payloads["entry.json"] == entry,
            "entry.jar payload matches loose entry.json",
            "entry.jar payload does not match loose entry.json",
        )

    apk_name = None
    apk_hash = None
    apk_size = None

    if v1 is not None:
        apps = v1.get("apps")
        if checker.check(
            isinstance(apps, list),
            "index-v1.json has an apps list",
            "index-v1.json is missing the apps list",
        ):
            app = next(
                (
                    a
                    for a in apps
                    if isinstance(a, dict) and a.get("packageName") == package
                ),
                None,
            )
            if checker.check(
                app is not None,
                f"index-v1.json apps contains {package}",
                f"index-v1.json apps does not contain {package}",
            ):
                suggested = as_int(app.get("suggestedVersionCode"))
                checker.check(
                    suggested == version_code,
                    f"index-v1.json suggestedVersionCode is {version_code}",
                    f"index-v1.json suggestedVersionCode is {app.get('suggestedVersionCode')!r}, expected {version_code}",
                )

        packages = v1.get("packages")
        if checker.check(
            isinstance(packages, dict),
            "index-v1.json has a packages map",
            "index-v1.json is missing the packages map",
        ):
            entries = packages.get(package)
            if checker.check(
                isinstance(entries, list) and len(entries) > 0,
                f"index-v1.json packages contains {package}",
                f"index-v1.json packages does not contain {package}",
            ):
                matches = [
                    p
                    for p in entries
                    if isinstance(p, dict) and as_int(p.get("versionCode")) == version_code
                ]
                if checker.check(
                    len(matches) > 0,
                    f"index-v1.json has versionCode {version_code} for {package}",
                    f"index-v1.json has no versionCode {version_code} for {package}",
                ):
                    pkg = matches[0]
                    checker.check(
                        str(pkg.get("versionName")) == version_name,
                        f"index-v1.json versionName is {version_name}",
                        f"index-v1.json versionName is {pkg.get('versionName')!r}, expected {version_name!r}",
                    )
                    apk_name = pkg.get("apkName")
                    checker.check(
                        apk_name == f"{package}_{version_code}.apk",
                        f"index-v1.json apkName is {apk_name}",
                        f"index-v1.json apkName is {apk_name!r}, expected {package}_{version_code}.apk",
                    )
                    hash_type = str(pkg.get("hashType", "")).lower()
                    checker.check(
                        hash_type == "sha256",
                        "index-v1.json hashType is sha256",
                        f"index-v1.json hashType is {hash_type!r}, expected sha256",
                    )
                    apk_hash = normalize_sha256(pkg.get("hash"))
                    checker.check(
                        re.fullmatch(r"[0-9a-f]{64}", apk_hash or "") is not None,
                        "index-v1.json APK hash is a SHA-256 hex digest",
                        f"index-v1.json APK hash is invalid: {pkg.get('hash')!r}",
                    )
                    apk_size = as_int(pkg.get("size"))
                    checker.check(
                        apk_size is not None,
                        "index-v1.json APK size is present",
                        f"index-v1.json APK size is invalid: {pkg.get('size')!r}",
                    )
                    checker.check(
                        normalize_sha256(pkg.get("signer")) == expected_signer,
                        "index-v1.json APK signer matches the release certificate",
                        "index-v1.json APK signer does not match the release certificate",
                    )
    else:
        checker.fail(
            "index-v1.json structural checks could not run because the file is missing or not a JSON object"
        )

    if v2 is not None:
        packages2 = v2.get("packages")
        if checker.check(
            isinstance(packages2, dict),
            "index-v2.json has a packages map",
            "index-v2.json is missing the packages map",
        ):
            pkg2 = packages2.get(package)
            if checker.check(
                isinstance(pkg2, dict),
                f"index-v2.json packages contains {package}",
                f"index-v2.json packages does not contain {package}",
            ):
                meta2 = pkg2.get("metadata")
                if checker.check(
                    isinstance(meta2, dict),
                    "index-v2.json package has metadata",
                    "index-v2.json package is missing metadata",
                ):
                    preferred = normalize_sha256(meta2.get("preferredSigner"))
                    checker.check(
                        re.fullmatch(r"[0-9a-f]{64}", preferred) is not None
                        and preferred == expected_signer,
                        "index-v2.json preferredSigner matches the release certificate",
                        f"index-v2.json preferredSigner is {meta2.get('preferredSigner')!r}, expected {expected_signer}",
                    )
                versions = pkg2.get("versions")
                if checker.check(
                    isinstance(versions, dict) and len(versions) > 0,
                    f"index-v2.json has versions for {package}",
                    f"index-v2.json has no versions for {package}",
                ):
                    matches2 = []
                    for version in versions.values():
                        if not isinstance(version, dict):
                            continue
                        manifest = version.get("manifest")
                        if isinstance(manifest, dict) and as_int(
                            manifest.get("versionCode")
                        ) == version_code:
                            matches2.append(version)
                    if checker.check(
                        len(matches2) > 0,
                        f"index-v2.json has versionCode {version_code} for {package}",
                        f"index-v2.json has no versionCode {version_code} for {package}",
                    ):
                        ver = matches2[0]
                        manifest = ver.get("manifest") or {}
                        checker.check(
                            str(manifest.get("versionName")) == version_name,
                            f"index-v2.json versionName is {version_name}",
                            f"index-v2.json versionName is {manifest.get('versionName')!r}, expected {version_name!r}",
                        )
                        file_info = ver.get("file") or {}
                        file_name = str(file_info.get("name", "")).lstrip("/")
                        checker.check(
                            file_name == f"{package}_{version_code}.apk",
                            f"index-v2.json file name is {file_name}",
                            f"index-v2.json file name is {file_name!r}, expected {package}_{version_code}.apk",
                        )
                        v2_hash = normalize_sha256(file_info.get("sha256"))
                        if apk_hash is None:
                            apk_hash = v2_hash
                        checker.check(
                            re.fullmatch(r"[0-9a-f]{64}", v2_hash) is not None
                            and v2_hash == apk_hash,
                            "index-v2.json APK hash matches index-v1.json",
                            f"index-v2.json APK hash ({file_info.get('sha256')!r}) does not match index-v1.json ({apk_hash!r})",
                        )
                        v2_size = as_int(file_info.get("size"))
                        if apk_size is None:
                            apk_size = v2_size
                        checker.check(
                            v2_size is not None and v2_size == apk_size,
                            "index-v2.json APK size matches index-v1.json",
                            f"index-v2.json APK size ({file_info.get('size')!r}) does not match index-v1.json ({apk_size!r})",
                        )
                        signer2 = manifest.get("signer") or {}
                        signer_hashes = (
                            signer2.get("sha256")
                            if isinstance(signer2, dict)
                            else None
                        )
                        checker.check(
                            isinstance(signer_hashes, list)
                            and any(
                                normalize_sha256(s) == expected_signer
                                for s in signer_hashes
                            ),
                            "index-v2.json manifest signer matches the release certificate",
                            "index-v2.json manifest signer does not match the release certificate",
                        )
    else:
        checker.fail(
            "index-v2.json structural checks could not run because the file is missing or not a JSON object"
        )

    if entry is not None:
        index_info = entry.get("index")
        if checker.check(
            isinstance(index_info, dict),
            "entry.json has an index entry",
            "entry.json is missing the index entry",
        ):
            index_name = str(index_info.get("name", "")).lstrip("/")
            checker.check(
                index_name == "index-v2.json",
                "entry.json points at index-v2.json",
                f"entry.json index name is {index_name!r}, expected index-v2.json",
            )
            if v2_path.is_file():
                checker.check(
                    normalize_sha256(index_info.get("sha256")) == sha256_file(v2_path),
                    "entry.json index-v2.json hash matches the file",
                    "entry.json index-v2.json hash does not match the file",
                )
                checker.check(
                    as_int(index_info.get("size")) == v2_path.stat().st_size,
                    "entry.json index-v2.json size matches the file",
                    "entry.json index-v2.json size does not match the file",
                )
            num_packages = as_int(index_info.get("numPackages", 0))
            checker.check(
                num_packages is not None and num_packages >= 1,
                "entry.json reports at least one package",
                f"entry.json numPackages is invalid: {index_info.get('numPackages')!r}",
            )
    else:
        checker.fail(
            "entry.json structural checks could not run because the file is missing or not a JSON object"
        )

    checker.check(
        apk_name is not None,
        "index-v1.json provided the release APK name",
        "index-v1.json did not provide the release APK name (apkName is missing)",
    )

    # Verify the actual APK in repo/ and compare with the source artifact.
    if apk_name:
        repo_apk = repodir / apk_name
        if checker.check(
            repo_apk.is_file() and repo_apk.stat().st_size > 0,
            f"repository APK exists: repo/{apk_name}",
            f"Missing repository APK: {repo_apk}",
        ):
            actual_hash = sha256_file(repo_apk)
            actual_size = repo_apk.stat().st_size
            checker.check(
                apk_hash == actual_hash,
                "repository APK SHA-256 matches the index",
                "repository APK SHA-256 does not match the index",
            )
            checker.check(
                apk_size == actual_size,
                "repository APK size matches the index",
                f"repository APK size ({actual_size}) does not match the index ({apk_size!r})",
            )
            if source_apk is not None:
                if checker.check(
                    source_apk.is_file(),
                    f"source APK exists: {source_apk}",
                    f"Missing source APK: {source_apk}",
                ):
                    source_hash = sha256_file(source_apk)
                    checker.check(
                        source_hash == actual_hash,
                        "repository APK matches the downloaded Android artifact",
                        "repository APK does not match the downloaded Android artifact",
                    )


def find_forbidden_secret_files(root: Path) -> list[Path]:
    if not root.exists():
        return []
    found: list[Path] = []
    for path in root.rglob("*"):
        if not path.is_file():
            continue
        name = path.name.lower()
        suffix = path.suffix.lower()
        if suffix in FORBIDDEN_SECRET_SUFFIXES or any(
            part in name for part in FORBIDDEN_SECRET_NAME_PARTS
        ):
            found.append(path)
    return found


def verify_tree(repo_dir: Path, pages_root: Path, strict_pages_layout: bool,
                checker: Checker) -> None:
    nojekyll = pages_root / ".nojekyll"
    checker.check(
        nojekyll.is_file(),
        "Pages .nojekyll exists at the artifact root",
        f"Missing GitHub Pages .nojekyll file: {nojekyll}",
    )
    roots = sorted({repo_dir.resolve(), pages_root.resolve()})
    forbidden: list[Path] = []
    for root in roots:
        for path in find_forbidden_secret_files(root):
            if path not in forbidden:
                forbidden.append(path)
    checker.check(
        len(forbidden) == 0,
        "no keystore or secret files are present in the generated or published tree",
        f"Keystore or secret files must not be published: {[str(p) for p in forbidden]}",
    )
    status_paths = [
        repo_dir / "repo" / "status",
        pages_root / "fdroid" / "repo" / "status",
    ]
    present_status = [
        str(path)
        for path in status_paths
        if path.exists() or path.is_symlink()
    ]
    checker.check(
        len(present_status) == 0,
        "repo/status is absent from the working and published repositories",
        f"repo/status must not be present in the working or published tree: {present_status}",
    )

    if strict_pages_layout:
        if checker.check(
            pages_root.is_dir(),
            f"Pages artifact root exists: {pages_root}",
            f"Missing Pages artifact root: {pages_root}",
        ):
            unexpected_root = [
                entry.name
                for entry in pages_root.iterdir()
                if entry.name not in {".nojekyll", "fdroid"}
            ]
            checker.check(
                len(unexpected_root) == 0,
                "Pages artifact root contains only .nojekyll and fdroid/",
                f"Unexpected entries in Pages artifact root: {unexpected_root}",
            )
            fdroid_dir = pages_root / "fdroid"
            if checker.check(
                fdroid_dir.is_dir(),
                "Pages artifact contains fdroid/",
                f"Missing Pages fdroid directory: {fdroid_dir}",
            ):
                unexpected_fdroid = [
                    entry.name for entry in fdroid_dir.iterdir() if entry.name != "repo"
                ]
                checker.check(
                    len(unexpected_fdroid) == 0,
                    "Pages fdroid/ contains only repo/ (no config.yml, metadata, or keystore)",
                    f"Unexpected entries under pages/fdroid: {unexpected_fdroid}",
                )
                checker.check(
                    (fdroid_dir / "repo").is_dir(),
                    "Pages artifact contains fdroid/repo/",
                    f"Missing published repository directory: {fdroid_dir / 'repo'}",
                )
        symlinks = [
            str(path) for path in pages_root.rglob("*") if path.is_symlink()
        ]
        checker.check(
            len(symlinks) == 0,
            "Pages artifact contains no symlinks",
            f"Symlinks must not be published: {symlinks}",
        )


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verify a generated F-Droid binary repository"
    )
    parser.add_argument(
        "--repo-dir",
        required=True,
        type=Path,
        help="F-Droid working directory containing config.yml, metadata/, and repo/",
    )
    parser.add_argument(
        "--pages-root",
        type=Path,
        default=None,
        help="GitHub Pages artifact root containing .nojekyll and fdroid/repo/ "
        "(defaults to the parent of --repo-dir for legacy working trees)",
    )
    parser.add_argument("--package", required=True, help="Android package name")
    parser.add_argument("--version-code", required=True, type=int)
    parser.add_argument("--version-name", required=True)
    parser.add_argument(
        "--signer-sha256",
        required=True,
        help="Release APK signing certificate SHA-256 (with or without colons)",
    )
    parser.add_argument(
        "--apk",
        type=Path,
        default=None,
        help="Optional source APK to compare with the repository APK",
    )
    parser.add_argument(
        "--metadata",
        type=Path,
        default=None,
        help="Optional rendered metadata YAML path (defaults to metadata/<package>.yml)",
    )
    args = parser.parse_args()

    repo_dir = args.repo_dir.resolve()
    pages_root_explicit = args.pages_root is not None
    pages_root = args.pages_root.resolve() if pages_root_explicit else repo_dir.parent
    expected_signer = normalize_sha256(args.signer_sha256)
    checker = Checker()

    if not checker.check(
        re.fullmatch(r"[0-9a-f]{64}", expected_signer) is not None,
        "release signer SHA-256 is a valid 64-character hex digest",
        f"Invalid release signer SHA-256: {args.signer_sha256!r}",
    ):
        print(f"Verification failed with {len(checker.errors)} error(s).", file=sys.stderr)
        return 1

    metadata_path = (
        args.metadata
        if args.metadata is not None
        else repo_dir / "metadata" / f"{args.package}.yml"
    )
    if pages_root_explicit:
        repo_data_dir = pages_root / "fdroid" / "repo"
    else:
        repo_data_dir = repo_dir / "repo"

    verify_tree(repo_dir, pages_root, pages_root_explicit, checker)
    verify_config(repo_dir, checker)
    verify_metadata(
        metadata_path,
        args.version_name,
        args.version_code,
        expected_signer,
        checker,
    )
    verify_index_files(
        repo_data_dir,
        args.package,
        args.version_name,
        args.version_code,
        expected_signer,
        args.apk,
        checker,
    )

    if checker.errors:
        print(
            f"F-Droid repository verification FAILED with {len(checker.errors)} error(s):",
            file=sys.stderr,
        )
        for error in checker.errors:
            print(f"  - {error}", file=sys.stderr)
        return 1

    print(
        f"F-Droid repository verification PASSED ({checker.passed} checks) for "
        f"{args.package} {args.version_name} ({args.version_code})."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
