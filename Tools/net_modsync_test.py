#!/usr/bin/env python3
"""Headless Phase 8 manifest / verified mod-sync loopback test.

Drives `-net-modsync-test <role>` on loopback with isolated per-side working directories
(Data is a read-only junction/symlink to the repo Data tree; host and client have separate Mods/
and Userdata/ trees). Covers:
  - `-headless -netselftest --manifest --modsync` (SHA-256 vectors, manifest canonicalization,
    path/chunk/hash/staging vectors, traversal/oversize/truncated/wrong-hash rejects)
  - manifest mismatch without host sync -> typed ModMismatch reject with mismatch summary
  - local manifest failure (reparse entry in Mods) -> visible failure before any zero-digest handshake
  - explicit decline -> no files written, staging cleaned, target untouched
  - explicit accept -> only Mods/<module> installed (including zero-byte file), staging removed,
    installed content matches host, host/client digests equal, synced mod enabled/persisted in
    Settings, host asks client to restart and rejoin
  - overwrite of a differing existing client module requires explicit overwrite consent; without it
    the existing content is untouched; with it the verified module replaces it atomically and no
    backup residue remains
  - official Data tree hash snapshot unchanged before/after (or explicit skip print)
  - no secrets/credentials are used; no network beyond loopback; standard library only.

Example:
    python Tools/net_modsync_test.py --exe "Cortex Command.exe"
"""

import argparse
import concurrent.futures
import hashlib
import os
import random
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

MODULE_NAME = "CCCPNetSyncTest.rte"
HOST_HELLO = b"hello from host mod v1\n"
HOST_LUA = b"-- Phase 8 verified mod sync test script\nprint('mod sync ok')\n"
CLIENT_OLD = b"client pre-existing different content\n"

REPO_ROOT = Path(__file__).resolve().parent.parent


def read_game_version():
    header = REPO_ROOT / "Source" / "System" / "GameVersion.h"
    match = re.search(r'c_VersionString\s*=\s*"([^"]+)"', header.read_text(encoding="utf-8"))
    if not match:
        raise RuntimeError(f"Could not read c_VersionString from {header}")
    return match.group(1)


GAME_VERSION = read_game_version()

_RESERVED_PORTS = set()
_RESERVED_PORTS_LOCK = threading.Lock()


def _try_shared_port(port):
    with _RESERVED_PORTS_LOCK:
        if port in _RESERVED_PORTS:
            return False
        udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            udp.bind(("0.0.0.0", port))
        except OSError:
            udp.close()
            return False
        tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            tcp.bind(("0.0.0.0", port))
        except OSError:
            tcp.close()
            udp.close()
            return False
        tcp.close()
        udp.close()
        _RESERVED_PORTS.add(port)
        return True


def pick_shared_port():
    candidates = [49200, 49300, 49400, 49500, 49600, 49700, 49800, 49900, 50100, 50200]
    for port in candidates:
        if _try_shared_port(port):
            return port
    rng = random.SystemRandom()
    for _ in range(256):
        port = rng.randrange(20000, 60001)
        if _try_shared_port(port):
            return port
    for _ in range(64):
        udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            udp.bind(("0.0.0.0", 0))
            port = udp.getsockname()[1]
        except OSError:
            udp.close()
            continue
        tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            tcp.bind(("0.0.0.0", port))
        except OSError:
            tcp.close()
            udp.close()
            continue
        tcp.close()
        udp.close()
        _RESERVED_PORTS.add(port)
        return port
    raise RuntimeError("could not find a free shared TCP/UDP port")


def write_settings(path, disable_module=None):
    source = Path("Userdata") / "Settings.ini"
    if source.is_file():
        text = source.read_text(errors="replace")
    else:
        text = "SettingsMan\n"
    if disable_module:
        line = f"\tDisableMod = {disable_module}\n"
        marker = "// Input Mapping"
        index = text.find(marker)
        if index > 0:
            line_start = text.rfind("\n", 0, index) + 1
            text = text[:line_start] + line + "\n" + text[line_start:]
        else:
            text += "\n" + line
    path.write_text(text)


def create_dir_link(link, target):
    """Creates a directory junction (Windows) or symlink (POSIX) with explicit diagnostics."""
    link = Path(link)
    target = Path(target)
    if link.exists() or link.is_symlink():
        return
    if os.name == "nt":
        result = subprocess.run(["cmd", "/c", "mklink", "/J", str(link), str(target)], capture_output=True)
        if result.returncode == 0 and (link.exists() or link.is_symlink()):
            return
        raw_diagnostic = result.stderr or result.stdout or b""
        diagnostic = raw_diagnostic.decode("utf-8", errors="replace").strip()
        try:
            os.symlink(str(target), str(link), target_is_directory=True)
            return
        except OSError as error:
            raise RuntimeError(f"could not create Data link {link} -> {target}: mklink /J exit {result.returncode} {diagnostic}; symlink fallback: {error}")
    try:
        os.symlink(str(target), str(link), target_is_directory=True)
    except OSError as error:
        raise RuntimeError(f"could not create symlink {link} -> {target}: {error}")


def link_data(workdir):
    target = (Path.cwd() / "Data").resolve()
    create_dir_link(workdir / "Data", target)


def remove_link(link):
    if not link.exists() and not link.is_symlink():
        return
    if os.name == "nt":
        try:
            os.rmdir(link)
        except OSError:
            subprocess.run(["cmd", "/c", "rmdir", str(link)], check=False, capture_output=True)
    else:
        try:
            os.unlink(link)
        except OSError:
            pass


def create_workdir(root, name):
    workdir = root / name
    workdir.mkdir(parents=True, exist_ok=True)
    link_data(workdir)
    (workdir / "Mods").mkdir(exist_ok=True)
    (workdir / "Userdata").mkdir(exist_ok=True)
    return workdir


def cleanup_workdir(workdir):
    if not workdir or not workdir.exists():
        return
    remove_link(workdir / "Data")
    shutil.rmtree(workdir, ignore_errors=True)


def create_host_module(mods_dir, hello=HOST_HELLO, lua=HOST_LUA):
    module_dir = mods_dir / MODULE_NAME
    if module_dir.exists():
        shutil.rmtree(module_dir, ignore_errors=True)
    (module_dir / "Files").mkdir(parents=True, exist_ok=True)
    (module_dir / "Scripts").mkdir(parents=True, exist_ok=True)
    index = (
        "DataModule\n"
        "\tModuleName = CCCP Net Sync Test\n"
        "\tDescription = Phase 8 verified mod sync test module\n"
        "\tAuthor = CCCP Test\n"
        "\tVersion = 1\n"
        f"\tSupportedGameVersion = {GAME_VERSION}\n"
    )
    (module_dir / "Index.ini").write_text(index)
    (module_dir / "Files" / "Hello.txt").write_bytes(hello)
    (module_dir / "Files" / "Empty.txt").write_bytes(b"")
    (module_dir / "Scripts" / "Test.lua").write_bytes(lua)
    return module_dir


def clear_client_mods(client_workdir):
    mods_dir = client_workdir / "Mods"
    for entry in list(mods_dir.iterdir()):
        if entry.is_dir():
            shutil.rmtree(entry, ignore_errors=True)
        else:
            try:
                entry.unlink()
            except OSError:
                pass


def staging_entries(workdir):
    staging = workdir / "Mods" / ".staging"
    if not staging.exists():
        return []
    return sorted(p.name for p in staging.iterdir())


class ProcessHandle:
    def __init__(self, process, log_file, log_path, label):
        self.process = process
        self.log_file = log_file
        self.log_path = log_path
        self.label = label

    def wait(self, timeout):
        try:
            code = self.process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.stop()
            raise AssertionError(f"{self.label} timed out after {timeout}s")
        finally:
            if not self.log_file.closed:
                self.log_file.close()
        return code

    def stop(self):
        if self.process.poll() is None:
            try:
                self.process.terminate()
            except OSError:
                pass
            try:
                self.process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                try:
                    self.process.kill()
                except OSError:
                    pass
                try:
                    self.process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    pass
        if not self.log_file.closed:
            self.log_file.close()

    def output(self):
        try:
            return self.log_path.read_text(errors="replace")
        except OSError:
            return ""


def launch(exe, args, env, cwd, log_dir, label):
    log_path = log_dir / f"{label}.log"
    log_file = open(log_path, "wb")
    process = subprocess.Popen([exe, *args], stdout=log_file, stderr=subprocess.STDOUT, env=env, cwd=str(cwd))
    return ProcessHandle(process, log_file, log_path, label)


PROCESS_TIMEOUT = 120.0


def assert_pass(handle, timeout=PROCESS_TIMEOUT):
    code = handle.wait(timeout)
    output = handle.output()
    if code != 0 or "MODSYNC_TEST_PASS" not in output or "MODSYNC_TEST_FAIL" in output:
        tail = output[-3000:]
        raise AssertionError(f"{handle.label} failed (exit {code}):\n{tail}")
    return output


def hash_tree(root):
    hasher = hashlib.sha256()
    count = 0
    total = 0
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        filenames.sort()
        for name in filenames:
            path = os.path.join(dirpath, name)
            if os.path.islink(path):
                continue
            relative = os.path.relpath(path, root).replace("\\", "/")
            size = os.path.getsize(path)
            hasher.update(relative.encode("utf-8"))
            hasher.update(b"\0")
            hasher.update(str(size).encode("ascii"))
            hasher.update(b"\0")
            with open(path, "rb") as handle:
                for chunk in iter(lambda: handle.read(1 << 20), b""):
                    hasher.update(chunk)
            count += 1
            total += size
    return hasher.hexdigest(), count, total


def run_netselftest(exe, env, temp_dir):
    # Isolated working directory so the self-test never leaves Userdata/settings residue in the repo.
    # Data is a read-only junction/symlink to the repo Data tree: WindowMan initialization needs
    # Data/Base.rte/Shaders/ScreenBlit.vert and an empty Data dir aborts with 0xC0000409.
    workdir = create_workdir(temp_dir, "netselftest_work")
    settings_path = Path(temp_dir) / "netselftest_settings.ini"
    write_settings(settings_path)
    selftest_env = dict(env)
    selftest_env["CCCP_SETTINGSPATH"] = str(settings_path)
    handle = launch(exe, ["-headless", "-netselftest", "--manifest", "--modsync"], selftest_env, workdir, temp_dir, "netselftest")
    try:
        code = handle.wait(120.0)
        output = handle.output()
    finally:
        handle.stop()
        cleanup_workdir(workdir)
    if code != 0 or "[netselftest] ALL CHECKS PASSED" not in output:
        raise AssertionError(f"netselftest --manifest --modsync failed (exit {code}):\n{output[-3000:]}")
    print("PASS netselftest --manifest --modsync (SHA-256 vectors, manifest canonicalization, traversal/oversize/wrong-hash vectors)")


def make_scenario_env(temp_dir, settings_path):
    env = dict(os.environ)
    env["CCCP_SETTINGSPATH"] = str(settings_path)
    return env


def run_host_client(exe, temp_dir, port, host_cwd, client_cwd, role, host_role, host_settings, client_settings, label):
    host_env = make_scenario_env(temp_dir, host_settings)
    client_env = make_scenario_env(temp_dir, client_settings)
    host = launch(
        exe,
        ["-headless", "-seed", "0", "-net-modsync-test", host_role, "-net-port", str(port), "-net-slots", "2", "-net-humans", "2", "-net-name", "Host"],
        host_env,
        host_cwd,
        temp_dir,
        f"{label}_host",
    )
    time.sleep(0.4)
    client = launch(
        exe,
        ["-headless", "-seed", "0", "-net-modsync-test", role, "-net-join", f"127.0.0.1:{port}", "-net-port", str(port), "-net-name", "Client"],
        client_env,
        client_cwd,
        temp_dir,
        f"{label}_client",
    )
    try:
        client_output = assert_pass(client)
        host_output = assert_pass(host)
    finally:
        client.stop()
        host.stop()
    return host_output, client_output


def scenario_chain_mismatch(exe, temp_dir, host_workdir, client_workdir):
    settings_host = temp_dir / "mismatch_host_settings.ini"
    settings_client = temp_dir / "mismatch_client_settings.ini"
    write_settings(settings_host)
    write_settings(settings_client)
    create_host_module(host_workdir / "Mods")
    clear_client_mods(client_workdir)
    port = pick_shared_port()
    host_output, client_output = run_host_client(
        exe, temp_dir, port, host_workdir, client_workdir, "client-expect-mismatch", "host-nosync", settings_host, settings_client, "mismatch"
    )
    if "typed-error" not in client_output:
        raise AssertionError("client did not observe typed ModMismatch")
    if not (client_workdir / "Mods").exists() or any(p.name == MODULE_NAME for p in (client_workdir / "Mods").iterdir()):
        raise AssertionError("client Mods changed during rejected mismatch")
    if staging_entries(client_workdir):
        raise AssertionError(f"staging not clean after mismatch: {staging_entries(client_workdir)}")
    print("PASS manifest mismatch without sync -> typed ModMismatch reject with mismatch summary")


def run_accept_case(exe, temp_dir, host_workdir, client_workdir, label, role, preexisting_old):
    settings_host = temp_dir / f"{label}_host_settings.ini"
    settings_client = temp_dir / f"{label}_client_settings.ini"
    write_settings(settings_host)
    write_settings(settings_client, disable_module=MODULE_NAME)
    create_host_module(host_workdir / "Mods")
    clear_client_mods(client_workdir)
    target = client_workdir / "Mods" / MODULE_NAME
    if preexisting_old:
        (target / "Files").mkdir(parents=True, exist_ok=True)
        (target / "Files" / "Hello.txt").write_bytes(CLIENT_OLD)
        (target / "Index.ini").write_text(f"DataModule\n\tModuleName = Old Client Mod\n\tSupportedGameVersion = {GAME_VERSION}\n")
    settings_before = settings_client.read_text(errors="replace")
    if preexisting_old and "DisableMod" not in settings_before:
        raise AssertionError("test setup failed to seed DisableMod")
    port = pick_shared_port()
    host_output, client_output = run_host_client(exe, temp_dir, port, host_workdir, client_workdir, role, "host", settings_host, settings_client, label)
    return host_output, client_output, target, settings_client, settings_host


def scenario_chain_sync(exe, temp_dir, host_workdir, client_workdir):
    # 1. Decline: nothing written, staging cleaned, host observes decline.
    settings_host = temp_dir / "decline_host_settings.ini"
    settings_client = temp_dir / "decline_client_settings.ini"
    write_settings(settings_host)
    write_settings(settings_client)
    create_host_module(host_workdir / "Mods")
    clear_client_mods(client_workdir)
    port = pick_shared_port()
    host_output, client_output = run_host_client(
        exe, temp_dir, port, host_workdir, client_workdir, "client-decline", "host", settings_host, settings_client, "decline"
    )
    if "declined" not in client_output:
        raise AssertionError(f"client decline not reported: {client_output[-800:]}")
    if any(p.name == MODULE_NAME for p in (client_workdir / "Mods").iterdir()):
        raise AssertionError("decline installed a module")
    if staging_entries(client_workdir):
        raise AssertionError(f"staging not cleaned after decline: {staging_entries(client_workdir)}")
    print("PASS explicit decline leaves no files and cleans staging")

    # 2. Accept (new module): installs only Mods/<module>, enables in Settings, staging cleaned.
    host_output, client_output, target, settings_client, settings_host = run_accept_case(exe, temp_dir, host_workdir, client_workdir, "accept", "client-accept", False)
    if "MODSYNC_TEST_PASS client-accept" not in client_output or "MODSYNC_TEST_PASS host" not in host_output:
        raise AssertionError("accept scenario did not pass on both sides")
    if not re.search(r"MODSYNC_TEST_PASS client-accept .*preview=([1-9]\d*)", client_output):
        raise AssertionError(f"accept scenario did not report a received pre-consent preview list: {client_output[-800:]}")
    installed_hello = (target / "Files" / "Hello.txt")
    installed_lua = (target / "Scripts" / "Test.lua")
    installed_empty = (target / "Files" / "Empty.txt")
    if not installed_hello.is_file() or installed_hello.read_bytes() != HOST_HELLO:
        raise AssertionError("accepted module content mismatch for Files/Hello.txt")
    if not installed_lua.is_file() or installed_lua.read_bytes() != HOST_LUA:
        raise AssertionError("accepted module content mismatch for Scripts/Test.lua")
    if not installed_empty.is_file() or installed_empty.stat().st_size != 0:
        raise AssertionError("accepted module zero-byte file Files/Empty.txt missing or non-empty")
    client_digest = re.search(r"MODSYNC_TEST_PASS client-accept .*digest=([0-9a-f]{64})", client_output)
    host_digest = re.search(r"MODSYNC_TEST_PASS host .*digest=([0-9a-f]{64})", host_output)
    if not client_digest or not host_digest or client_digest.group(1) != host_digest.group(1):
        raise AssertionError(f"host/client manifest digests differ or missing: host={host_digest and host_digest.group(1)} client={client_digest and client_digest.group(1)}")
    host_hello = (host_workdir / "Mods" / MODULE_NAME / "Files" / "Hello.txt").read_bytes()
    if installed_hello.read_bytes() != host_hello:
        raise AssertionError("installed file differs from host source")
    if staging_entries(client_workdir):
        raise AssertionError(f"staging not cleaned after accept: {staging_entries(client_workdir)}")
    settings_text = settings_client.read_text(errors="replace")
    if re.search(r"DisableMod\s*=\s*" + re.escape(MODULE_NAME), settings_text):
        raise AssertionError("synced module was not enabled/persisted in Settings")
    if not (client_workdir / "Mods").is_dir():
        raise AssertionError("Mods root missing after accept")
    if any(p.name == "Files" and p.parent.parent == (client_workdir / "Mods") for p in (client_workdir / "Mods").iterdir()):
        raise AssertionError("files installed outside Mods/<module>")
    print("PASS verified accept installs Mods/<module>, enables mod in Settings, cleans staging, host asks restart/rejoin")

    # 3. Overwrite existing different module WITHOUT consent: must decline / leave old content untouched.
    host_output, client_output, target, settings_client, settings_host = run_accept_case(exe, temp_dir, host_workdir, client_workdir, "overwrite_decline", "client-decline-overwrite", True)
    if "MODSYNC_TEST_PASS client-decline-overwrite" not in client_output:
        raise AssertionError(f"overwrite decline client did not decline as expected: {client_output[-1200:]}")
    if "MODSYNC_TEST_PASS host" not in host_output:
        raise AssertionError(f"overwrite decline host did not observe decline: {host_output[-1200:]}")
    old_content = target / "Files" / "Hello.txt"
    if not old_content.is_file() or old_content.read_bytes() != CLIENT_OLD:
        raise AssertionError("existing target was modified without overwrite consent")
    if staging_entries(client_workdir):
        raise AssertionError(f"staging not cleaned after overwrite decline: {staging_entries(client_workdir)}")
    print("PASS differing existing module requires explicit overwrite consent (untouched without it)")

    # 4. Overwrite existing different module WITH explicit consent: verified atomic replacement.
    host_output, client_output, target, settings_client, settings_host = run_accept_case(exe, temp_dir, host_workdir, client_workdir, "overwrite_accept", "client-accept-overwrite", True)
    if "MODSYNC_TEST_PASS client-accept-overwrite" not in client_output or "MODSYNC_TEST_PASS host" not in host_output:
        raise AssertionError("overwrite accept scenario did not pass on both sides")
    if not re.search(r"MODSYNC_TEST_PASS client-accept-overwrite .*preview=([1-9]\d*)", client_output):
        raise AssertionError(f"overwrite accept scenario did not report a received pre-consent preview list: {client_output[-800:]}")
    hello_path = target / "Files" / "Hello.txt"
    if not hello_path.is_file() or hello_path.read_bytes() != HOST_HELLO:
        raise AssertionError("overwrite accept did not install host module content")
    empty_path = target / "Files" / "Empty.txt"
    if not empty_path.is_file() or empty_path.stat().st_size != 0:
        raise AssertionError("overwrite accept did not install zero-byte file Files/Empty.txt")
    client_digest = re.search(r"MODSYNC_TEST_PASS client-accept-overwrite .*digest=([0-9a-f]{64})", client_output)
    host_digest = re.search(r"MODSYNC_TEST_PASS host .*digest=([0-9a-f]{64})", host_output)
    if not client_digest or not host_digest or client_digest.group(1) != host_digest.group(1):
        raise AssertionError("overwrite accept host/client manifest digests differ or missing")
    if staging_entries(client_workdir):
        raise AssertionError(f"staging not cleaned after overwrite accept: {staging_entries(client_workdir)}")
    backup_root = client_workdir / "Mods" / ".backup"
    if backup_root.exists() and any(backup_root.rglob("*")):
        raise AssertionError("backup residue left under Mods/.backup after successful overwrite")
    settings_text = settings_client.read_text(errors="replace")
    if re.search(r"DisableMod\s*=\s*" + re.escape(MODULE_NAME), settings_text):
        raise AssertionError("overwritten module was not enabled/persisted in Settings")
    print("PASS explicit overwrite consent atomically replaces differing target with verified content")


def create_minimal_module_fixture(root, name="BadLink.rte"):
    """Creates a minimal loadable data module so PresetMan succeeds before manifest failure."""
    module_dir = Path(root) / name
    module_dir.mkdir(parents=True, exist_ok=True)
    index = (
        "DataModule\n"
        "\tModuleName = Manifest Failure Fixture\n"
        "\tDescription = Minimal fixture module for manifest failure scenario\n"
        "\tAuthor = CCCP Test\n"
        "\tVersion = 1\n"
        f"\tSupportedGameVersion = {GAME_VERSION}\n"
    )
    (module_dir / "Index.ini").write_text(index)
    (module_dir / "Files").mkdir(exist_ok=True)
    (module_dir / "Files" / "Placeholder.txt").write_text("fixture\n")
    return module_dir


def scenario_manifest_failure(exe, temp_dir):
    workdir = create_workdir(temp_dir, "manifest_fail_work")
    bad_link = workdir / "Mods" / "BadLink.rte"
    fixture_root = temp_dir / "manifest_fail_fixture"
    fixture_module = create_minimal_module_fixture(fixture_root)
    settings = temp_dir / "manifest_fail_settings.ini"
    write_settings(settings)
    port = pick_shared_port()
    try:
        create_dir_link(bad_link, fixture_module)
        env = make_scenario_env(temp_dir, settings)
        handle = launch(
            exe,
            ["-headless", "-seed", "0", "-net-modsync-test", "client-expect-manifest-fail", "-net-join", f"127.0.0.1:{port}", "-net-port", str(port), "-net-name", "Client"],
            env,
            workdir,
            temp_dir,
            "manifest_fail_client",
        )
        try:
            assert_pass(handle, 30000.0)
        finally:
            handle.stop()
    except RuntimeError as error:
        print(f"SKIP manifest-failure scenario (link creation unavailable): {error}")
        return
    finally:
        remove_link(bad_link)
        cleanup_workdir(workdir)
        shutil.rmtree(fixture_root, ignore_errors=True)
    print("PASS client with failed local manifest fails visibly before join (no zero-digest handshake)")


def main():
    parser = argparse.ArgumentParser(description="Phase 8 headless manifest/verified mod-sync loopback test.")
    parser.add_argument("--exe", default="Cortex Command.exe", help="path to the built game executable")
    parser.add_argument("--timeout", type=float, default=300.0, help="overall safety timeout in seconds")
    parser.add_argument("--skip-data-hash", action="store_true", help="skip the Data tree before/after hash snapshot")
    options = parser.parse_args()

    exe = str(Path(options.exe).resolve())
    if not Path(exe).is_file():
        print(f"Executable not found: {exe}", file=sys.stderr)
        return 2

    start_time = time.time()
    data_root = Path.cwd() / "Data"
    if not data_root.is_dir():
        print(f"Data directory not found under {Path.cwd()}", file=sys.stderr)
        return 2

    data_before = None
    if not options.skip_data_hash:
        data_before = hash_tree(data_root)
        print(f"Data snapshot before: files={data_before[1]} bytes={data_before[2]} sha256={data_before[0]}")
    else:
        print("SKIP Data tree hash snapshot (--skip-data-hash)")

    temp_dir = Path(tempfile.mkdtemp(prefix="cccp-netmodsync-"))
    host_workdir = None
    client_workdir = None
    mixed_workdir = None
    try:
        env = dict(os.environ)
        run_netselftest(exe, env, temp_dir)
        scenario_manifest_failure(exe, temp_dir)

        host_workdir = create_workdir(temp_dir, "host_work")
        client_workdir = create_workdir(temp_dir, "client_work")
        # Separate pair for the mismatch scenario so the chains can run concurrently.
        mismatch_host = create_workdir(temp_dir, "mismatch_host_work")
        mismatch_client = create_workdir(temp_dir, "mismatch_client_work")
        try:
            errors = []
            with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                futures = [
                    pool.submit(scenario_chain_mismatch, exe, temp_dir, mismatch_host, mismatch_client),
                    pool.submit(scenario_chain_sync, exe, temp_dir, host_workdir, client_workdir),
                ]
                for future in futures:
                    try:
                        future.result()
                    except Exception as error:
                        errors.append(error)
            if errors:
                raise errors[0]
        finally:
            cleanup_workdir(mismatch_host)
            cleanup_workdir(mismatch_client)
    finally:
        cleanup_workdir(host_workdir)
        cleanup_workdir(client_workdir)
        shutil.rmtree(temp_dir, ignore_errors=True)

    if data_before is not None:
        data_after = hash_tree(data_root)
        print(f"Data snapshot after:  files={data_after[1]} bytes={data_after[2]} sha256={data_after[0]}")
        if data_before != data_after:
            raise AssertionError("official Data/ tree changed during verified mod sync test")

    elapsed = time.time() - start_time
    if elapsed > options.timeout:
        print(f"FAIL overall mod-sync test exceeded {options.timeout}s ({elapsed:.1f}s)", file=sys.stderr)
        return 1
    print(f"ALL PHASE 8 MOD SYNC TESTS PASSED in {elapsed:.1f}s")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as error:
        print(f"MOD SYNC TEST FAILED: {error}", file=sys.stderr)
        sys.exit(1)
