# Determinism Gate — Phase 2

Status: **NOT PASSED / PENDING Linux + Android arm64-v8a on-device — CROSSPLAY BLOCKED**
Date: 2026-12-31 (final verification after miniaudio audio backend; round-2 results retained below)
Card: `plan/in-progress/2.md`

## Gate Decision

The cross-platform determinism gate has **NOT PASSED** yet because Linux x64 and Android arm64-v8a on-device runs have not been executed. **Crossplay stays blocked** until every required platform run (Windows headless + windowed, Linux headless + windowed, Android x86_64 + arm64-v8a on device/emulator) exits 0 with matching traces/hashes and a PASS is recorded here.

### Trace-hash change note (unseen layers, B3)

`DeterminismChecker::HashSceneLayers` now hashes existing per-team unseen/fog layers in addition to the
terrain material bitmap, for both offline and network checkpoints. Trace hashes therefore changed for
scenes with unseen layers; all previously recorded traces (including the Windows and Android x86_64
emulator results retained below as historical evidence) are **stale** and must be re-recorded before any
record/verify or cross-platform comparison. The gate remains **NOT PASSED** (Linux x64 and Android
arm64-v8a on-device runs still not run); the historical results below are retained for reference only and
are not valid comparisons against post-B3 traces.

### Final verification — 2026-12-31 (after miniaudio audio backend + software-timed headless)

- Windows x64 build: **PASS**
- Default determinism suite: **2/2 PASS**
- Scripted windowed determinism suite: **6/6 PASS** (271.2 s; `Decision Day` seed 2 @1500 updates 3/3 PASS)
- `-headless -selftest`: **45 PASS**
- Android x86_64 emulator (`emulator-5554`, API 36) determinism harness: seed 0, 1500 updates, record + verify **PASS** against matching trace (88–92 s, `AAUDIO_OK`). **Emulator-only evidence; not a physical arm64-v8a device.**
- Windows final quick / Phase 12 final quick after FMOD deletion, clang-format, and `--no-daemon`: **PASS** (selftest 45 PASS; Android wrapper 58.8 s; no fmod artifacts)
- Linux x64 build + determinism: **NOT RUN**
- Android arm64-v8a on-device harness: **NOT RUN**

**Overall cross-platform gate remains NOT PASSED (crossplay blocked):** Windows x64 and the Android x86_64 emulator seed 0 run are recorded, but Linux x64 and Android arm64-v8a on-device determinism are still not run. The emulator result is not equivalent to a physical arm64-v8a device.

The earlier note in the round-2 section below that the Android x86_64 emulator harness was NOT RUN, and the note about latest static cleanup edits awaiting recompilation, are **superseded by this final verification section**; the round-2 history is retained for reference only.

### Round-2 runtime results recorded by the test-engineer on 2026-12-31 (historical)

- Windows build: **PASS**
- Android `assembleDebug`: **PASS**
- Default determinism suite: **2/2 PASS**
- Scripted headless determinism suite: **6/6 PASS**
- Scripted windowed determinism suite: **6/6 PASS** — the previously failing `Decision Day`, seed 1, update 275 `MOs updated` divergence now passes
- `scripts/build.ps1 -Target Windows -Configuration Final -RunTests`: **PASS**
- Linux x64 build + determinism: **NOT RUN**
- Android on-device/emulator harness (x86_64 and arm64-v8a): **NOT RUN**

The earlier windowed `Decision Day` divergence and the earlier Android Gradle `java.io.File` build failure are **resolved** by the round-2 results above; do not treat them as open defects. The fallback decision (same-platform lockstep only, crossplay deferred) remains pending until the missing Linux and Android on-device runs are completed; do not enable Phase 5 crossplay without a recorded full PASS.

## Execution Availability This Pass (historical — superseded by final verification above)

> Superseded: the static cleanup pass was subsequently compiled and verified in the final 2026-12-31 verification above (Windows build PASS, selftest 45 PASS, determinism suites PASS). The text below is retained as historical record of an earlier pass.

The implementation/fixer subagent for the latest static cleanup pass (Phase 3 carry-over fixes) had shell execution denied:

```
{"error":{"type":"permission.rejected","message":"Permission denied: shell"},"content":[]}
```

Therefore the latest static edits were validated by static read-back only by this subagent. The round-2 execution results listed above are the reported 2026-12-31 test-engineer results, not re-run by this subagent. No PASS is claimed for any command not executed.

## Implemented Static Controls (Code Present, Runtime Verification Pending for Latest Edits)

- `android/app/build.gradle.kts`: explicit `import java.io.File` and `File(raw)` replace the shadowed `java.io.File(raw)` reference; fail-closed release signing logic preserved. Round-2 Android `assembleDebug` PASS confirms the build is unblocked.
- `PlayerInputFrame` / `InputScript`: element masks are bounded to 34 bits; mouse button held/pressed/released masks are validated against `MAX_MOUSE_BUTTONS` bits (`c_MouseButtonMask`) in public setters, decode, and script parsing; modifier bits are validated against the defined six-bit mask (`c_ModifierMask`) in setters, decode, and script parsing. `SetDeviceClass` now validates `< InputDevice::DEVICE_COUNT` and returns whether it stored the value; `InputScript` checks the result. Empty scripts always produce an error.
- `SimConfig`: shared `Normalize()` / `Validate()` used by capture, apply, freeze and decode; fixed 60 Hz tick rate required; `c_EncodedSize == 22` compile-time checked; `Decode` requires exactly 22 bytes; `FreezeForMatch` rejects invalid configs. Capture reads the raw stored `NumberOfLuaStatesOverride` setting (not the determinism-derived getter). `PrepareForLaunch()` in the frozen-for-match branch now captures the raw host settings snapshot before applying the frozen seed offset so the snapshot preserves the original host seed for later restoration.
- Deterministic/scripted/network pre-init path: `Main.cpp` calls `SimConfig::PrepareForLaunch()` after `SettingsMan::Initialize()` and before `LuaMan::Initialize()`. Deterministic/scripted launches freeze the Lua state count to 4 and reseed the RNG with the frozen seed offset; `LuaMan::Initialize()` consumes the frozen count/seed and aborts clearly if the active Lua state count or initialized seed offset does not match the frozen config. `ActivityMan::StartActivity()` re-checks the initialized Lua state count/seed before applying a frozen config. Normal single-player launches do not force the deterministic Lua count and preserve user `Settings.ini` behavior.
- `SimConfig::Apply()` only mutates simulation settings/timer delta when a frozen or launch-prepared config is active; normal activities only snapshot settings and do not overwrite `Settings.ini`. `SettingsMan::UpdateSettingsFile()` wraps persistence in `SimConfig::PersistenceGuard`, restoring raw host settings during the write so frozen/host-lockstep values cannot be persisted.
- Injected input mode (`UInputMan::SetInputFrameSource(InjectedFrames)`): clears injected frames and all hardware keyboard/mouse/joystick state (`m_KeyboardStates`, `m_MouseStates`, previous/changed joystick states, joystick count, text input). Simulation-visible getters are frame-derived or neutral in injected mode: `GetInputElementState`/element helpers, `AnalogMoveValues`/`AnalogAimValues`/`AnalogCursorValues`, `GetAbsoluteMousePosition`, `GetMouseMovement`, mouse button state/held/pressed/released, mouse wheel, `GetPlayerInputDevice`, `GetPlayerDigitalAimSpeed`, `MouseUsedByPlayer` (frame device classes), `GetMenuDirectional` (frame device classes), `AnyKeyPress`, `AnyKeyOrJoyInput`, `AnyPress`, `AnyStartPress`, `AnyBackPress`, `GetKeyboardButtonState` / `KeyHeld` / `KeyPressed` / `KeyReleased`, joystick getters (`GetJoystickCount`, `JoystickActive`, `GetJoystickAxisCount`, `GetGamepadID`, `WhichJoyButtonHeld/Pressed`, `JoyButton*`, `JoyDirection*`, `AnalogAxisValue`, `AnyJoyInput`, `AnyJoyButtonPress`), and modifier reads. Mutating hardware mouse/window calls are no-ops in injected mode so injected simulation cannot write hardware state. Normal hardware mode paths are unchanged except for per-player modifier helpers used by `Controller` and `GameActivity`.
  - **Keyboard/scancode caveat:** in injected/lockstep mode the scancode-based keyboard getters (`KeyHeld`/`KeyPressed`/`KeyReleased`, `GetKeyboardButtonState`) reconstruct key state by matching the tested scancode against local control-scheme mappings. This is for local menus, debug and hardware compatibility only. Simulation and Lua code must read logical input elements via the element getters (`GetInputElementState`, `ElementHeld`/`ElementPressed`/etc.) and never scancode/keyboard getters, because local mappings can differ between peers (and Android has no keyboard player mapping).
  - **Modifier caveat:** global `Flag*State()` modifier reads use slot 0 semantics; per-player helpers (`Flag*StateForPlayer()`) are used where the player slot is known. Lua/simulation code that depends on modifiers should use per-player helpers or frame modifier bits, not the slot-0 global.
  - **Control-scheme caveat:** `GetControlScheme()` still returns the local mapping scheme used to map element masks, while simulation device-dependent logic must read `GetInputDevice()`/`GetPlayerInputDevice()` from the frame instead of local hardware. `HasTextInput()`/`GetTextInput()` return neutral because frames have no text input.
- `SimConfig::HashState()` is **handshake/metadata hashing only** (documented in `SimConfig.h`); the active simulation state hash in `DeterminismChecker::ComputeSimStateHash()` does not currently call it. Treat any future inclusion in the active state hash as a protocol/format change.
- Android harness (`Tools/determinism_android.ps1` + `Main.cpp`): `Main.cpp` accepts `-completion-marker <path>` and writes `ok` or `diverged` only after reaching the end of `main()`. The harness deletes the marker before launch, requires `am start -W` to report `Status: ok` without error text, waits for the completion marker with a bounded timeout (process disappearance alone is only an early-failure signal), requires marker content `ok`, and rejects `Determinism break!` / fatal crashes. Required `mkdir`/`push`/`pull` steps no longer ignore failures; the pulled trace must exist and be non-empty. Release behavior is unchanged (`CortexActivity` still ignores harness args unless debuggable); the existing bounded, safe Java argument reader was retained. The script sets `$PSNativeCommandUseErrorActionPreference = $false` so Windows PowerShell 5.1 does not turn informational adb stderr into terminating errors; failures are still checked through `$LASTEXITCODE` and explicit throws.
- Low items: `Main.cpp` reports a usage error and exits non-zero when `-seed`, `-input-script` (and other value-taking early flags) are missing their value at end of argv; `Tools/determinism_test.py` generated aim/cursor values now span the full int16 quantized range; CI Windows extended determinism step stages `Userdata/Settings.ini` and `fmod.dll` explicitly and Linux uses `python -m pip install meson` instead of `sudo pip`; missing includes and the four GUI headers in `RTEA.vcxproj` / `RTEA.vcxproj.filters` were added.
- Determinism trace state hashing includes the threaded Lua state count (`ComputeSimStateHash`), the per-slot player roster (active/human/remote flags, team and local screen; never presentation-only color), and only existing (lazily allocated) per-team unseen layers, so a Lua state count mismatch, a roster change or an unexpectedly allocated layer is covered by traces as well as the explicit startup/activity-start consistency checks. In direct-IP network sessions (`MultiplayerMan::IsNetRequested()`), the same routine hashes per-team unseen layers (they are no longer excluded from network traces/checksums) and canonicalizes only the presentation-only roster fields (remote flag and local screen index hashed as 0; active/human/team remain covered), so network checksums match across peers while covering unseen layers like offline.

## Commands Required to Prove the Gate

Run from repository root on a machine with build toolchains and devices/emulators. Record raw output and exit codes here when run.

### Windows build + determinism suite

```
msbuild /m /p:Configuration="Final" RTEA.sln
python Tools/determinism_test.py --seeds 0 1 2 --updates 1500 --verify-windowed --jobs 2 --scripted-inputs
python Tools/determinism_test.py
```

Latest results: Windows build PASS; default determinism 2/2 PASS; scripted windowed 6/6 PASS (271.2 s); `-headless -selftest` 45 PASS; round-2 scripted headless 6/6 PASS and `-RunTests` PASS retained (previous `Decision Day` seed 1 failure no longer reproduces).

### Linux build + determinism suite

```
meson setup build --buildtype=release -Ddebug_type=release -Db_lto=false -Db_pch=false
meson compile -C build
python Tools/determinism_test.py --exe build/CortexCommand --seeds 0 1 2 --updates 1500 --verify-windowed --jobs 2 --scripted-inputs
```

For a headless CI runner, wrap the windowed verification in `xvfb-run -a` (as wired in `.github/workflows/ci.yml`). Current status: **NOT RUN**.

### Android build + on-device harness

```
pwsh scripts/build-android.ps1 -Abi x86_64,arm64-v8a -Task assembleDebug
pwsh Tools/determinism_android.ps1 -Serial <x86_64-emulator-serial> -Abi x86_64 -Seeds 0 1 2
pwsh Tools/determinism_android.ps1 -Serial <arm64-device-serial> -Abi arm64-v8a -Seeds 0 1 2
```

Optional cross-platform comparison after generating desktop traces with `--trace-dir <dir>`:

```
pwsh Tools/determinism_android.ps1 -Serial <serial> -Abi <abi> -Seeds 0 1 2 -ExpectedTrace "<dir>/Dummy_Assault_on_Dummy_Assault,_seed_{seed}.trace"
```

The Android script generates its input scripts via the same `determinism_test.py:generate_input_script` function as desktop runs, so same seed/scenario/updates produce identical script bytes across platforms. Latest status: `assembleDebug` **PASS**; Android **x86_64 emulator** (`emulator-5554`, API 36) seed 0, 1500 updates record + verify **PASS** against matching trace (88–92 s, `AAUDIO_OK`; emulator-only evidence); **arm64-v8a on-device harness NOT RUN**.

### CI and local gate hook

```
pwsh scripts/build.ps1 -Target Windows -Configuration Final -RunTests
```

CI: `.github/workflows/ci.yml` runs `determinism` (Windows, baseline `-RunTests` plus extended scripted/windowed run with explicit settings/fmod staging) and `determinism-linux` (Linux, scripted/windowed run via Xvfb, `python -m pip install meson`). `.github/workflows/multiplatform-release.yml` already invokes `scripts/build.ps1 -Target Windows -Configuration Final -RunTests`. Local `-RunTests` reported PASS in round 2; CI workflow dispatch results: **NOT RUN / NOT VERIFIED**.

## Platform Results

| Platform | Headless | Windowed | Status |
|---|---|---|---|
| Windows x64 | PASS (default 2/2, scripted 6/6; selftest 45 PASS) | PASS (scripted 6/6) | PASS |
| Linux x64 | NOT RUN | NOT RUN | NOT RUN |
| Android x86_64 | build PASS; emulator harness seed 0, 1500 updates record+verify PASS against matching trace (88–92 s, `AAUDIO_OK`; emulator-only) | N/A | NOT PASSED (emulator evidence only) |
| Android arm64-v8a | build PASS; on-device harness NOT RUN | N/A | NOT RUN |

**Overall cross-platform gate status: NOT PASSED / PENDING Linux + Android arm64-v8a on-device.**

## Known limitations

- **PieMenu real-time timers (DR-DET-1 risk):** `PieMenu` uses real-time timers for hover, submenu-open, and enable/disable transitions (`PieMenu.cpp` `GetElapsedRealTimeMS`/`IsPastRealMS`/`SetRealTimeLimitMS`). This is a pre-existing DR-DET-1 risk for future network-compatible presets with non-modal pie slices/submenus. The current Net Test actor (Brain Case, `Default Actor Pie Menu` exposing only `BuyMenu`, which is removed in net sessions) leaves an empty pie menu, so the Phase 5 loopback is unaffected; these timers must be converted to sim-time (or network-compatible presets with pie menus filtered out) before enabling such presets in Phase 6/7.
- **`BuyMenuSlowMo.lua`:** reads the local `IsBuyGUIVisible(-1)` and changes `TimeScale`; it is incompatible with GUI-disabled net sessions. Do not mark `GAScripted` activities that depend on such scripts network-compatible without auditing them.
- These limitations do not change the cross-platform gate result, which remains **NOT PASSED** (Linux x64 and Android arm64-v8a on-device runs pending).

## Unverified Items

- Linux x64 build and determinism suite (headless + windowed).
- Android arm64-v8a on-device harness (x86_64 emulator seed 0 now passed; emulator is not a substitute for a physical arm64-v8a device).
- Scripted trace equality across platforms and headless vs windowed (same-platform Windows round 2 passed; cross-platform comparison pending Linux/Android runs).
- `ComputeSimStateHash` cross-platform record/verify equality on real runs (Windows round 2 passed).
- Pre-init Lua state count/seed freeze, settings non-persistence under `SimConfig::PersistenceGuard`, and frozen-branch raw-settings capture on real deterministic/scripted/network runs.
- Android debug harness completion-marker behavior and arm64 device trace.
- CI workflow syntax/dispatch and `scripts/build.ps1 -RunTests` runtime after latest static edits.
- Injected-input coverage of every Lua/entity path on real runs (including the keyboard/scancode and modifier caveats above and local `GetControlScheme()` mapping caveat).

Crossplay remains blocked until the required Linux and Android on-device commands are executed and produce a recorded PASS.
