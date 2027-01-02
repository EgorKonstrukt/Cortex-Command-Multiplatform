# Cortex Command Multiplatform (Cortex Command MP)

Cortex Command Multiplatform is a cross-platform, community-driven continuation of the Cortex Command Community Project, created and maintained by Zarrakun (EgorKonstrukt). It is based on the Cortex Command Community Project (CCCP), which continues the original Cortex Command by Data Realms, and is released under the GNU Affero General Public License v3.0. The project keeps the RTE engine, the `.rte` data/mod format, and the Lua scripting ecosystem while adding Android support, a unified build and release pipeline, a determinism harness, and a planned 16-player RTS multiplayer mode.

[![CI](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/ci.yml)
[![Meson Build](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/meson.yml/badge.svg?branch=main)](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/meson.yml)
[![Windows Build](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/msbuild.yml/badge.svg?branch=main)](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/msbuild.yml)
[![Multiplatform Release](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/multiplatform-release.yml/badge.svg?branch=main)](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/multiplatform-release.yml)
[![clang-format](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/clang-format.yml/badge.svg?branch=main)](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/actions/workflows/clang-format.yml)

[![License: AGPL v3](https://img.shields.io/badge/license-AGPL--3.0-blue.svg)](LICENSE)
[![Version](https://img.shields.io/badge/version-7.1.0-blue.svg)](Source/System/GameVersion.h)
![Platform: Windows x64](https://img.shields.io/badge/platform-Windows%20x64-lightgrey.svg)
![Platform: Linux](https://img.shields.io/badge/platform-Linux%20Meson-lightgrey.svg)
![Platform: Android](https://img.shields.io/badge/platform-Android%20arm64--v8a%20%2B%20x86__64-lightgrey.svg)

## Table of contents

- [Overview](#overview)
- [Status](#status)
- [Architecture](#architecture)
- [Multiplayer design (planned target)](#multiplayer-design-planned-target)
- [Player slots and colors](#player-slots-and-colors)
- [Determinism and testing](#determinism-and-testing)
- [Data, mods, and scenarios](#data-mods-and-scenarios)
- [Audio](#audio)
- [Build and development](#build-and-development)
- [Release and distribution](#release-and-distribution)
- [Repository layout](#repository-layout)
- [Contributing and credits](#contributing-and-credits)
- [Known limitations](#known-limitations)

## Overview

Cortex Command Multiplatform is the cross-platform continuation of the Cortex Command Community Project under GNU AGPL v3: a C++20 RTE engine with data-driven `.rte` modules (INI presets, LuaJIT 2.1 scripts with vendored deterministic table ordering), 8bpp palette-based OpenGL/GLES rendering (Allegro-compatible renderer plus ImGui), a custom INI-layout GUI, miniaudio + stb_vorbis audio, and SDL3.

| Fact | Value |
|---|---|
| Version | `7.1.0` (`Source/System/GameVersion.h`; Meson project version `7.1.0-dev`) |
| License | GNU AGPL v3 (`LICENSE`) |
| Languages | C++20, C, Lua (LuaJIT 2.1), Java (Android SDL layer), Kotlin DSL (Gradle), PowerShell, Python |
| Data format | `.rte` modules with INI presets and Lua scripts; 23 official modules in `Data/` |
| Platforms | Windows x64 (MSVC), Android `arm64-v8a` + `x86_64` (API 24+), Linux/macOS via Meson (GCC >= 13; clang unsupported) |
| Build systems | MSBuild (`RTEA.sln`), Meson >= 1.6 + Ninja, Gradle AGP 9.0.1 + CMake 3.31.6 + NDK 30.0.16248370 |
| Audio engine | Vendored miniaudio 0.11.26 + stb_vorbis 1.25 (open source; FMOD removed in card 12) |
| Network status | No networked multiplayer yet; transport and lockstep are Phases 4-10 |
| Simulation tick | Fixed 60 Hz (`c_DefaultDeltaTimeS`); `SimConfig::c_FixedSimTickRateHz = 60` |
| Players | 16 logical player slots and 16 teams; at most 4 local screens (`c_MaxScreenCount = 4`) |
| Network port | 47600 TCP (control) + UDP (inputs), planned |
| Resolution | Default 960x540, minimum 640x360; menus use a 960x600 logical canvas |

## Status

Current state as of this writing:

- **Platforms:** Windows builds with MSVC `Final` through `scripts/build.ps1`; single-player, menus, editors, mod manager, Lua scripting, and save/load work (round-2 verification recorded PASS for the build and determinism suites). Android `assembleDebug` builds for `arm64-v8a` and `x86_64`, with touch controls, native-resolution settings UI, and bundled `Data/` asset extraction; the Android `x86_64` emulator determinism harness passed seed 0, but on-device `arm64-v8a` determinism and the cross-platform gate remain pending (emulator + Windows evidence only). A Linux/macOS Meson build path exists and CI defines Linux build and determinism jobs; Linux build/determinism results are not yet recorded in the gate. `multiplatform-release.yml` now also builds and packages `CortexCommand-Linux-<version>.tar.gz` (with a staged `-headless -selftest` smoke run) and publishes the signed APK to a self-hosted F-Droid repository via a GitHub Pages Actions deployment (implemented and validated locally; a live tag/dispatch run is not yet triggered).
- **Determinism:** fixed 60 Hz simulation, `SimConfig`, `PlayerInputFrame`, injected input mode, `DeterminismChecker::ComputeSimStateHash`, trace record/verify, `-headless -selftest`, and an Android harness (`Tools/determinism_android.ps1`) exist. Windows x64 passed headless + windowed runs and the Android `x86_64` emulator harness passed seed 0 (emulator + Windows evidence only); the cross-platform gate is **not passed** pending Linux and Android `arm64-v8a` on-device runs (see below).
- **Phase 3 slice (implemented and verified; card 3 in QA):** 16 player/16 team engine limits, `PlayerColorTable`, local-vs-remote slot model, additive Lua enums (`PLAYER_5..16`, `TEAM_5..16`), the offline `NetGameActivity : GameActivity` "Net Test" preset with the "Net Test Arena" scene, and lazy per-team unseen layers. Windows build/self-test/determinism and the Android `assembleDebug` build are recorded PASS (Android `x86_64` emulator determinism seed 0 passed); Linux and Android `arm64-v8a` on-device gate runs remain unrecorded.
- **Multiplayer:** no networked lobby, transport, or lockstep gameplay yet. Legacy RakNet netcode (`NetworkServer`, `NetworkClient`, `NetworkMessages.h`, `MultiplayerGame`, `MultiplayerServerLobby`) is excluded from both build systems and is reference only. New multiplayer work is Phases 4-10.

### Determinism gate

Source: `.context/DETERMINISM-GATE.md` (final verification 2026-12-31: Windows x64 PASS, `-headless -selftest` 45 PASS, default 2/2, scripted windowed 6/6, Android `x86_64` emulator seed 0 record+verify PASS; emulator-only evidence, not physical arm64-v8a; Linux x64 and arm64-v8a on-device NOT RUN).

| Platform | Build | Headless | Windowed | Status |
|---|---|---|---|---|
| Windows x64 | PASS | PASS (default 2/2, scripted 6/6) | PASS (scripted 6/6) | PASS |
| Linux x64 | NOT RUN | NOT RUN | NOT RUN | NOT RUN |
| Android x86_64 | `assembleDebug` PASS | emulator harness seed 0 PASS | N/A | NOT PASSED (emulator evidence only) |
| Android arm64-v8a | `assembleDebug` PASS | on-device harness NOT RUN | N/A | NOT RUN |

**Overall cross-platform gate: NOT PASSED, pending Linux and Android `arm64-v8a` on-device runs. Crossplay is blocked until every required platform run exits 0 with matching traces/hashes and a PASS is recorded in `.context/DETERMINISM-GATE.md`.** Windows x64 plus the Android `x86_64` emulator seed 0 run are the only evidence so far; Linux x64 and Android `arm64-v8a` on-device runs remain NOT RUN; do not treat the table above as a full cross-platform pass.

### Phase roadmap

Live status lives on the plan board (`plan/`). Cards 1-9, 11, and 12 are in `qa`; card 10 is in `qa` for the Phase 10 restart-only rejoin fallback; no cards are `draft` or `in-progress`.

| Phase | Card | Title | Board status | Summary |
|---|---|---|---|---|
| 1 | `plan/qa/1.md` | Build and release baseline | qa | Unified `scripts/build.ps1`, fail-closed release signing, single release publisher, CI format and determinism gates |
| 2 | `plan/qa/2.md` | Determinism and input-injection gate | qa | `PlayerInputFrame`, `InputScript`, `SimConfig`, `ComputeSimStateHash`, trace harness, Android harness, cross-platform gate record |
| 3 | `plan/qa/3.md` | 16-player / 16-color / team engine slice | qa | Verified: 16 logical slots/teams, `PlayerColorTable`, local vs remote slots, offline `NetGameActivity`, Net Test preset/scene; selftest and determinism verified (gate pending Linux/arm64) |
| 4 | `plan/qa/4.md` | Transport and handshake foundation | qa | `.context/NET-PROTOCOL.md`, `NetSocket`/`NetProtocol`/`NetConnection`, TCP/UDP on port 47600, `-netselftest`, Android multicast lock |
| 5 | `plan/qa/5.md` | Lockstep gameplay slice | qa | `MultiplayerMan`, direct-IP host/join `NetGameActivity`, input bundles, delay D, stalls, 60-tick checksum pause |
| 6 | `plan/qa/6.md` | RTS lobby, browser, chat and scenario UX | qa | 32bpp `MultiplayerMenuGUI` on 960x600, LAN discovery + direct IP, 16-slot room, chat, scenario picker, status overlay |
| 7 | `plan/qa/7.md` | Internet/tournament hardening and dedicated host | qa | Adaptive D, NACK/resend cache, rate limits, AI takeover, match-control orders, `-headless -host`, input log/replay, load/fuzz tests |
| 8 | `plan/qa/8.md` | Mod/script manifest and verified sync | qa | `ModManifest` SHA-256 digest in handshake, opt-in consent, staged verified sync to `Mods/`, never touches `Data/` |
| 9 | `plan/qa/9.md` | Tournament transport security and NAT convenience | qa | Vendored Monocypher, password challenge-response, encrypted control channel, authenticated UDP, optional UPnP/NAT-PMP, security review |
| 10 | `plan/qa/10.md` | Rejoin/resync and spectator (risk-gated) | qa | Risk-gated fallback: restart-only rejoin — mid-match rejoin and spectators disabled with a visible typed reason; dropped slot stays deterministic AI; fresh-lobby restart; offline input-log replay audit; full snapshot+replay resync deferred (`.context/RESYNC-DECISION.md`) |
| 11 | `plan/qa/11.md` | Linux release artifact + self-hosted F-Droid publishing | qa | Verified (local workflow validation): `linux` job + `CortexCommand-Linux-<version>.tar.gz`, fail-closed `fdroid` job deployed via GitHub Pages Actions, F-Droid repo metadata/fastlane/docs; live tag/dispatch run not yet triggered |
| 12 | `plan/qa/12.md` | Replace proprietary audio backend with miniaudio OSS backend | qa | Verified: miniaudio + stb_vorbis backend, FMOD removed from builds/artifacts/licenses, official F-Droid no longer blocked by proprietary audio (build recipe/owner approval still required); DSP processing, async decode, voice stealing, and audio reference/perf harness remain documented follow-ups |

Workstreams in `qa`: card 11 (Linux release asset + self-hosted F-Droid repository; implemented and validated locally, live workflow run not yet triggered) and card 12 (miniaudio/stb_vorbis audio backend replacing the former proprietary FMOD backend; implemented and verified, documented parity follow-ups remain). Workflow/branding/version policy is documented in `AGENTS.md` (autonomous commits/pushes for verified work, Conventional Commits, SemVer `x.y.z`, plan board rules, determinism gates). New music assets were added as compressed OGG under `Data/Base.rte/Music/New/`.

## Architecture

### Engine architecture

```mermaid
flowchart TD
    subgraph Platform["Platform and input"]
        SDL["SDL3 window, events, audio device"]
        Android["android/ Gradle project, AndroidStorage, CortexActivity"]
        Touch["TouchControls"]
        UInput["UInputMan capture and injected frame mode"]
    end
    subgraph Core["Simulation core at fixed 60 Hz"]
        Timer["TimerMan"]
        Scene["SceneMan"]
        Movable["MovableMan"]
        Activity["ActivityMan, GameActivity, NetGameActivity"]
        Preset["PresetMan"]
        Lua["LuaMan and LuaJIT 2.1 bindings"]
        Determinism["DeterminismChecker, SimConfig, PlayerInputFrame"]
    end
    subgraph Render["Rendering"]
        Frame["FrameMan"]
        Renderer["Renderer and rlgl"]
        ImGui["ImGui"]
    end
    subgraph Audio["Audio"]
        AudioMan["AudioMan and MusicMan"]
        Miniaudio["miniaudio + stb_vorbis backend"]
    end
    subgraph UI["Menus and HUD"]
        MenuMan["MenuMan and GUIControlManager"]
        Menus32["32bpp menus and planned lobby"]
        HUD8["8bpp palette HUD"]
    end
    subgraph DataLayer["Data modules"]
        RTE["Data tree with .rte modules and Index.ini include trees"]
        Mods["Mods/ and Userdata/"]
    end
    SDL --> UInput
    Android --> UInput
    Touch --> UInput
    UInput --> Timer
    UInput --> Activity
    Timer --> Scene
    Timer --> Movable
    Scene --> Activity
    Movable --> Activity
    Determinism --> Timer
    Determinism --> UInput
    Preset --> RTE
    Preset --> Mods
    Preset --> Scene
    Preset --> Activity
    Lua --> Activity
    Lua --> Scene
    Activity --> Renderer
    Scene --> Renderer
    Renderer --> Frame
    Renderer --> ImGui
    Frame --> Menus32
    Frame --> HUD8
    MenuMan --> Menus32
    MenuMan --> Activity
    Activity --> AudioMan
    Scene --> AudioMan
    AudioMan --> Miniaudio
```

### Module boundaries

| Path | Responsibility |
|---|---|
| `Source/System/` | Engine primitives, constants, serialization, `DeterminismChecker`, `SimConfig`, `PlayerInputFrame`, `InputScript`, `PlayerColorTable`, platform storage, future `NetSocket`, `NetConnection`, `NetProtocol`, `ModManifest`; no GUI or gameplay policy |
| `Source/Entities/` | Simulation entities and presets (`Activity`, `GameActivity` base behavior, `Actor`, `MovableObject`, `Scene`, ...); no GUI or platform UI dependencies |
| `Source/Managers/` | Process-wide services (`PresetMan`, `SceneMan`, `ActivityMan`, `SettingsMan`, `UInputMan`, `AudioMan`, `MusicMan`, `MenuMan`, `LuaMan`, ...); future `MultiplayerMan`; no GUI dependencies and no transport types leaked into gameplay/menu code |
| `Source/Activities/` | Game modes and editors: `GameActivity`, `GAScripted`, `NetGameActivity`, editor activities; excluded legacy `MultiplayerGame`/`MultiplayerServerLobby` remain reference only |
| `Source/Menus/` | Out-of-game menus, settings, scenario picker, mod manager, future `MultiplayerMenuGUI`; consume manager APIs only |
| `Source/GUI/` | Custom INI-layout GUI framework (`GUIControlManager`, `UIFramework`, `TouchUI`, `Wrappers/GUIInputWrapper`), ImGui, raylib `rlgl` helpers |
| `Source/Lua/` | LuaJIT bindings (`LuaMan` binding files, `LuaAdapters`); additive, deterministic APIs; client Lua is untrusted and never the authority for session or match state |
| `Source/Renderer/` | `Draw`, `BigTexture`, `RenderTarget`, `Shader`, graphical primitives, GL check |
| `android/` | Gradle project (AGP 9.0.1), Java SDL activity layer, manifest, resources, Data asset packaging; `Source/System/AndroidStorage.*` and `TouchControls.*` are the only Android integration points (`__ANDROID__` guards or platform helpers, never direct JNI in gameplay) |
| `Data/` | 23 official `.rte` modules (INI presets, Lua scripts, sprites, audio); no global `Data/Index.ini`, module roots are `Data/<Module>.rte/Index.ini` |
| `Mods/`, `Userdata/` | Third-party mods and runtime settings/saves; ignored by Git |
| `Tools/` | Determinism harness and AI benchmarks (`determinism_test.py`, `determinism_android.ps1`, `ai_battle_benchmark.py`, `ai_duel_benchmark.py`) |
| `scripts/` | `build.ps1` (single build entry point) and `build-android.ps1` |
| `.github/` | Workflows, composite actions, format scripts, issue templates |
| `.context/` | Normative design rules, determinism gate, private sessions (never committed); `NET-PROTOCOL.md` will be added before net implementation |
| `plan/` | Plan board cards (`draft`, `in-progress`, `qa`, `complete`) and board conventions |

Design notes:

- **Managers, entities, presets:** process-wide singletons (`g_PresetMan`, `g_SceneMan`, `g_ActivityMan`, `g_SettingsMan`, `g_UInputMan`, ...) expose services; simulation objects derive from `Entity`/`MovableObject` and use `Serializable`/`Reader`/`Writer` for INI and save data, with `EntityAllocation`/`ConcreteClassInfo` where applicable. Code style follows `.clang-format` (4-column tabs, attached braces, `m_` members, `g_` manager macros, `RTE` namespace).
- **Data modules:** `PresetMan::LoadDataModule` and `LoadAllDataModules` read `.rte` directories via their `Index.ini` include trees; official modules load first, then `Mods/` and `Userdata/` modules. Gameplay code does not hard-code module paths beyond conventions.
- **Rendering and UI:** in-game rendering is palette-indexed 8bpp OpenGL/GLES; out-of-game menus use a 32bpp high-resolution path with a 960x600 logical canvas (`UI::S/X/Y`), default resolution 960x540, minimum 640x360. New interactive controls must work with mouse/keyboard and Android touch; Android-specific layouts stay behind `__ANDROID__` guards. In-game HUD remains palette-safe 8bpp (nearest-fit markers or a 32bpp overlay unless a palette audit is documented).
- **Input:** desktop keyboard/mouse/gamepad and Android `TouchControls` feed `UInputMan`. In normal play, simulation reads live hardware; in deterministic/injected/lockstep mode, `UInputMan` reads only per-tick `PlayerInputFrame` data.
- **Determinism constraints:** IEEE-stable FP flags are pinned in `meson.build` (`-ffp-contract=off`, `-fno-fast-math`, `-frounding-math`, `-fsignaling-nans`, `-msse2` on x86/x86_64) and `RTEA.vcxproj` (`/fp:precise /arch:SSE2`). Simulation uses sim ticks only, never real-time timers, wall clock, frame pacing, rendering, or audio; RNG is seeded and synchronized; simulation-affecting settings are frozen in `SimConfig`; simulation must run identically under `-headless`.

## Multiplayer design (planned target)

> Everything in this section is the approved target design from `.context/DESIGN-RULES.md` (approved 2026-12-30), to be implemented in Phases 4-10. It is not implemented yet. No `MultiplayerMan`, transport, lobby, or network protocol code exists at the time of writing; `.context/NET-PROTOCOL.md` must be written before Phase 4 implementation begins.

Goal: RTS-style multiplayer with a host-authoritative lobby, reliable LAN/internet play, chat, scenario selection, mod/script sync, 16 players with fixed colors and teams, PC/Android crossplay, tournament-grade reliability, and a dedicated headless host.

### Target architecture

```mermaid
flowchart LR
    subgraph Host["Host, trusted referee"]
        HostLobby["Host-authoritative lobby and roster"]
        HostMM["MultiplayerMan"]
        HostSim["NetGameActivity simulation 60 Hz"]
        HostLog["Checksum audit, input log, optional headless host"]
    end
    subgraph Clients["Clients, slots 1 to 16, desktop and Android"]
        ClientUI["MultiplayerMenuGUI and NetGameActivity overlay"]
        ClientMM["MultiplayerMan"]
        ClientSim["Deterministic simulation 60 Hz"]
    end
    subgraph Transport["Transport on port 47600, planned"]
        TCP["TCP reliable ordered control channel"]
        UDP["UDP unordered unreliable input channel"]
    end
    subgraph Discovery["Discovery and connectivity"]
        LAN["LAN UDP broadcast discovery, Android MulticastLock"]
        Direct["Direct IP and manual port forwarding"]
        NAT["Optional best-effort UPnP/NAT-PMP"]
    end
    HostLobby --> HostMM
    HostMM --> TCP
    TCP --> ClientMM
    ClientMM --> UDP
    UDP --> HostMM
    HostMM --> HostSim
    ClientMM --> ClientSim
    HostSim --> HostLog
    ClientUI --> ClientMM
    LAN -.-> Direct
    NAT -.-> Direct
```

### Sequence: handshake, lobby, match start, ticks, checksums

```mermaid
sequenceDiagram
    participant C as Client
    participant H as Host

    Note over C,H: Planned target design, Phases 4 to 10
    C->>H: TCP handshake request with magic, protocol version, game version, activity and scenario identity, mod manifest digest, SimConfig hash
    H->>H: Validate identity, version, scenario, manifest digest, capacity, optional password
    alt Compatible and admitted
        H-->>C: Handshake response with slot, roster revision, config hash, delay D, RTT and jitter samples
        H-->>C: Lobby state with 16 slots, teams, colors, ready flags, spectators
        C->>H: Lobby intent, ready or team change, or chat message
        H-->>C: Host-confirmed lobby state delta
        H-->>C: Match start with seed, SimConfig, roster, delay D, input-log settings
        loop Every 60 Hz tick T
            C->>H: UDP input frame for its slot at tick T plus D
            H->>H: Collect frames for tick T and wait for complete bundle or grace deadline
            H-->>C: UDP input bundle for tick T, redundant packets
            C->>C: Advance tick T only when the complete bundle is present
            opt Every 60 ticks
                C->>H: TCP checksum report with tick and ComputeSimStateHash result
                H->>H: Compare hashes, on mismatch pause match and report tick, slot, hashes
            end
        end
    else Rejected
        H-->>C: Handshake reject with typed reason
    end
```

### Transport and protocol

- **Two channels on the same numeric port 47600:** reliable ordered TCP for control, unordered unreliable UDP for gameplay inputs. Raw platform sockets (WinSock2 on Windows, POSIX on Linux/Android); `ws2_32` is linked in both build systems on Windows. IPv4 LAN/internet direct connections are v1 scope; IPv6 is out of scope.
- **Why the split:** lobby/chat/mod-manifest/checksum/match-control traffic needs delivery and ordering; 60 Hz input frames must not suffer TCP head-of-line blocking. Inputs are sent redundantly and cached for bounded NACK/resend over the reliable channel in Phase 7.
- **Versioned binary protocol and bounds:** fixed-width little-endian fields with explicit serialization helpers; no packed structs, no `memcpy` of structs or untrusted sizes on the wire, and no reuse of legacy `NetworkMessages.h` IDs or structs. Every inbound message uses length-delimited bounds-checked decode; tick windows, slot ownership, and ranges are validated; per-connection token-bucket rate limits apply; invalid UTF-8 is rejected and control characters stripped; failures close with no unbounded allocation.
- **Spec first:** `.context/NET-PROTOCOL.md` is written and versioned before implementation and kept in sync with code (framing, message IDs, encodings, state machines, limits, timeouts, selftest vectors). Framing outline: `[u32 length LE][u16 type LE][payload]` with bounded message/fragment/reassembly limits.

### Handshake, message classes, limits

Handshake fields: protocol magic and version, game version (`Source/System/GameVersion.h`), activity/scenario identity, mod-manifest digest (empty placeholder in Phase 4, computed in Phase 8), and `SimConfig` hash/encoded config. Typed reject reasons include `VersionMismatch`, `GameVersionMismatch`, `ActivityMismatch`, `ScenarioMismatch`, `ModMismatch`, `Full`, `PasswordRequired`, `AuthFailed`, `ProtocolError`, `Timeout`, `ShuttingDown`.

| Message class | Channel | Purpose and limits |
|---|---|---|
| Handshake request/response/reject | TCP | Admission check, typed fail-fast reasons, bounded timeouts, capability negotiation |
| Lobby state, deltas, intents | TCP | Host-authoritative roster: slot, team, color, ready flag, host role, spectator flag; clients send intents and display only host-confirmed state |
| Chat | TCP | Host-relayed all/team chat; max 240 UTF-8 bytes; 5 messages/second rate limit; invalid UTF-8 rejected; control characters stripped; sender and scope shown |
| Mod manifest and file sync | TCP | Manifest request/digest/diff, sync offer/accept/decline, bounded chunks, per-chunk and per-file SHA-256, progress/errors (Phase 8) |
| Match control | TCP | Start config, pause/resume/surrender/end orders, slot AI-takeover orders; reliable, ordered, tick-barriered, idempotent |
| Input frames and bundles | UDP | `PlayerInputFrame` at most 48 bytes per player per tick; `S_INPUT_BUNDLE` at most 1200 bytes UDP payload; tick + slot mask + frames; redundant sends |
| Checksum reports | TCP | Deterministic state hash from `DeterminismChecker::ComputeSimStateHash` every 60 ticks; mismatch pauses the match with tick, slot, and hashes |
| Liveness, RTT, diagnostics | TCP + UDP | Heartbeat, integer-microsecond RTT/jitter, timeouts, structured status counters (bytes, RTT, jitter, loss, ticks stalled) |

Other limits: player names at most 24 UTF-8 bytes; bounded message/fragment/reassembly sizes and count; bounded input bundle window and resend cache; per-connection rate limits for control, chat, input, and discovery traffic.

### Lockstep tick pipeline

```mermaid
flowchart TD
    HW["Local hardware or touch input"] --> Capture["UInputMan captures once per tick"]
    Capture --> Frame["PlayerInputFrame, integer quantized, 48 bytes per player per tick"]
    Frame --> Send["Send redundant UDP input packets to host"]
    Send --> HostV["Host validates slot ownership, tick window, bounds"]
    HostV --> Bundle["Host sequences and broadcasts S_INPUT_BUNDLE per tick"]
    Bundle --> Check{"Complete bundle for tick T?"}
    Check -->|No| Stall["All peers stall at tick T and show waiting for slot X"]
    Stall --> Grace{"Host grace timeout elapsed?"}
    Grace -->|No| Poll["Keep polling network, do not advance simulation"]
    Poll --> Check
    Grace -->|Yes| AI["Host sends reliable slot-control order: deterministic AI or no-input at explicit tick"]
    AI --> Apply["Apply bundle to UInputMan frame source, local slot reads frames too"]
    Check -->|Yes| Apply
    Apply --> Sim["Advance frozen SimConfig simulation at 60 Hz"]
    Sim --> Tick{"Every 60 ticks checksum"}
    Tick -->|Match| Next["Continue to next tick"]
    Tick -->|Mismatch| Pause["Pause match and report tick, slot, hashes"]
    Sim --> End["Host loss ends match, no migration in v1"]
    Sim --> Rejoin["Phase 10 fallback: no mid-match rejoin/spectate (restart-only)"]
```

- **Host-sequenced lockstep at 60 Hz:** every peer simulates the same tick sequence from the same start state and the host's ordered per-tick input bundles. A peer never advances without the complete bundle for the next tick and never injects input outside its own slot/tick window. No prediction, rollback, or world streaming in v1.
- **Input capture and delay D:** local input is captured once per tick into an integer-quantized `PlayerInputFrame`; during lockstep every slot (local included) reads frames, never hardware. One input delay `D` is fixed at match start from integer RTT/jitter measurements, identically on all peers: LAN 2 ticks, internet 4-12 ticks, values above the cap rejected with a visible reason. Local frames are captured for tick `T + D`; the host prefills ticks `0..D-1` at start.
- **Stalls and AI takeover:** a missing bundle stalls all peers at the same tick with a visible "waiting for slot X" state. After the host's grace timeout, the host converts the slot to deterministic AI/no-input at an explicit tick through a reliable order every peer applies. Host loss ends the match; v1 has no in-match host migration.
- **Checksums every 60 ticks:** peers report a deterministic state hash (same routine as `DeterminismChecker::CheckpointSimState`; scene layers at lower rate) to the host every 60 ticks. Any mismatch pauses the match and reports tick, slot, and hashes; the match never silently continues. Checksums detect divergence, not cheating.
- **Rejoin and spectators (Phase 10, risk-gated):** the Phase 10 risk gate selected the documented fallback **restart-only rejoin** (see `.context/RESYNC-DECISION.md`). Full snapshot+replay resync is deferred; mid-match rejoin and spectators are disabled with a visible typed reason, a dropped player becomes deterministic AI after the grace timeout and cannot rejoin, there is no hot-join, and the host restarts a fresh lobby/match with the same activity/scenario/seed. Recorded input logs remain auditable offline via `-net-replay`.
- **Tournament model:** the host is the trusted referee. Tournament sessions require a trusted headless host, allowlisted/no mods, checksum auditing, and saved input logs; no client anti-cheat guarantee is made. Modded Lua is trusted code.

### Connectivity

- **LAN discovery:** UDP broadcast discovery with an Android `MulticastLock` helper (`CHANGE_WIFI_MULTICAST_STATE` permission, JNI confined to the platform layer/`AndroidStorage.cpp`), plus direct IP entry and persisted favorites.
- **Internet:** manual port forwarding of TCP and UDP port 47600; optional best-effort UPnP/NAT-PMP behind a setting (default off). v1 has no NAT punch-through and no relay, and no external service is required. Every connect attempt has a bounded timeout and a specific user-visible failure reason.
- **Phase 9 security:** optional password challenge-response (password never sent on the wire; password from UI or `CCCP_NET_PASSWORD` env only, never argv/logs); reviewed vendored Monocypher (no custom crypto) for AEAD-encrypted TCP control traffic and token-bound authenticated UDP inputs with anti-replay tick window; hosts can require encryption and reject plaintext clients; unencrypted sessions are visibly labeled. Structured `key=value` net logs redact secrets and chat bodies.

### Lobby UI target (Phase 6)

- `MultiplayerMenuGUI` in `Source/Menus/`, owned by `MenuMan`/`MainMenuGUI` on the 32bpp menu path (not an Activity), layout in `Data/Base.rte/GUIs/MultiplayerMenuGUI.ini` on the unified 960x600 canvas with `UI::S/X/Y` and `TouchUI::MenuSkin()`.
- **Screens:** Browser (LAN hosts, direct IP, favorites, name/players/version/mod status, typed connect failures); Host setup (player name at most 24 UTF-8 bytes, port default 47600, optional password, max players 2-16, host-only activity/scenario choice); Room (16-slot scrollable roster with team, color swatch from `PlayerColorTable`, ready, host role, spectator; all/team chat; scenario picker; start); Connecting/Error.
- **Interaction:** mouse, keyboard, and Android touch; large touch targets; scrollable lists; text fields invoke the Android soft keyboard; Back/Esc navigation; no hover-only or right-click-only actions.
- **Scenario filter:** only Activity presets with `NetworkCompatible = 1` appear (`NetGameActivity` first; `GAScripted` presets only after auditing for 16 players/teams and determinism). Host selection propagates with identical activity, scene, seed, `SimConfig`, delay D, and roster; errors return to the lobby with a reason.
- **In-game overlay:** palette-safe HUD text for waiting/AI-takeover/paused/surrendered/desync states and ping, loss, RTT, and stall status.

### Current multiplayer-related code

- `Source/Activities/NetGameActivity.h/.cpp` exists as an **offline** 16-slot runner: host/local slot 0 owns screen 0; slots 1-15 run as AI/scripted players on teams 2-16. Its "Net Test" preset (`NetworkCompatible = 1`, `ShowInMenus = 0`, `MaxPlayerSupport = 16`) and "Net Test Arena" scene (`Data/Base.rte/Scenes/NetTestArena.ini`, included from `Scenes.ini`) exist in `Data/Base.rte/`.
- `PlayerColorTable` and the 16-slot/remote-slot model are implemented. The Phase 5-10 multiplayer stack exists: `MultiplayerMan`, `MultiplayerMenuGUI`, `NetSocket`, `NetConnection`, `NetProtocol`, `NetGameActivity`, `.context/NET-PROTOCOL.md`, `Tools/net_lockstep_test.py`, `Tools/net_lobby_test.py`, `Tools/net_load_test.py`, `Tools/net_fuzz.py`, `Tools/net_modsync_test.py`, `Tools/net_rejoin_test.py` (Phase 10 restart-only rejoin fallback e2e, `--fallback`).
- Implemented CLI entry points: `-net-host [port]`, `-net-join <ip[:port]>`, `-net-port <n>`, `-net-slots <2..16>`, `-net-humans <2..16>`, `-net-name <name>`, `-net-record-input <path>` (Phase 5/7); `-headless -host` with `-port`, `-maxplayers`, `-net-slots`, `-activity`, `-autostart`, `-net-log`, `-net-replay`, `-require-encryption` (Phase 7/9); `-netselftest [--fuzz] [--manifest] [--modsync] [--security] [--resync]` (Phase 4+).

## Player slots and colors

```mermaid
flowchart TD
    Slots["Players::MaxPlayerCount = 16 logical slots"] --> Local["Local human: screen 0 to 3"]
    Slots --> Remote["Remote human: human, screen -1, no local GUI"]
    Slots --> AI["AI or inactive: no local device or screen"]
    Local --> Screens["c_MaxScreenCount = 4 local screens, never 16"]
    Remote --> OneView["Network gameplay uses one local screen, screen 0"]
    Slots --> Teams["Activity::MaxTeamCount = 16 teams"]
    Slots --> Color["PlayerColorTable: 16 colors, slot presentation metadata"]
    Color --> Lobby["32bpp lobby and network metadata: exact 24-bit RGB"]
    Color --> HUD["8bpp HUD: nearest palette-safe marker 0 to 3"]
    Color -.-> NoSim["Never read by simulation or state hash"]
    Teams --> TeamMarker["GetMarkerIndexForTeam wraps team to palette-safe marker"]
```

- `Players::MaxPlayerCount = 16` and `Activity::MaxTeamCount = 16`; `c_MaxScreenCount = 4` (and `c_MaxLocalPlayerCount = 4`) remain the local screen/UI limit. Legacy `c_MaxClients = 4` is untouched for reference code; new code uses `c_MaxNetClients = 16`.
- Slot kinds: local human (owns screen 0-3), remote human (`human = true`, screen `-1`, no local screen or GUI allocation), and AI/inactive. A slot never assumes ownership of a screen.
- Lua enums are additive: existing `PLAYER_1..PLAYER_4` and `TEAM_1..TEAM_4` keep their names; `PLAYER_5..PLAYER_16` and `TEAM_5..TEAM_16` are added.
- Color is assigned per player slot by the host, independent of team; active players have unique colors and collisions resolve to the lowest free color index (`FindLowestFreeColorIndex(uint16_t usedMask)`).
- Color is presentation/session metadata only: it must never affect simulation outcomes or be included in state hashes.

| Index | Name | Hex | Index | Name | Hex |
|---:|---|---|---:|---|---|
| 0 | Red | `#E6194B` | 8 | Lime | `#D2F53C` |
| 1 | Blue | `#0082C8` | 9 | Pink | `#FABED4` |
| 2 | Green | `#3CB44B` | 10 | Teal | `#008080` |
| 3 | Yellow | `#FFE119` | 11 | Lavender | `#DCBEFF` |
| 4 | Orange | `#F58231` | 12 | Brown | `#AA6E28` |
| 5 | Purple | `#911EB4` | 13 | Maroon | `#800000` |
| 6 | Cyan | `#46F0F0` | 14 | Navy | `#000080` |
| 7 | Magenta | `#F032E6` | 15 | White | `#E6E6E6` |

HUD limits: the in-game HUD is palette-indexed 8bpp and cannot render arbitrary RGB. `PlayerColorTable::GetPaletteSafeIndex` maps a color to the nearest of four existing marker colors (red, green, blue, yellow) by squared RGB distance; `GetMarkerIndexForTeam(team)` wraps the team index and returns a palette-safe marker. Exact 24-bit colors are used for the 32bpp lobby, session/network metadata, and UI swatches. A 32bpp overlay or a documented palette audit is required for anything beyond markers; full sprite recoloring is not in scope.

## Determinism and testing

```mermaid
flowchart TD
    Launch["Deterministic, scripted, or network launch"] --> Prep["SimConfig::PrepareForLaunch before LuaMan::Initialize"]
    Prep --> Freeze["Frozen SimConfig: 60 Hz, Lua states 4 with seed offset, AIUpdateInterval, NumberOfLuaStatesOverride, ForceImmediatePathingRequestCompletion, PathFinderGridNodeSize"]
    Freeze --> Apply["Apply at ActivityMan::StartActivity; Settings.ini persistence guarded"]
    Input["Hardware or touch input"] --> Capture["UInputMan capture once per tick"]
    Capture --> Frame["PlayerInputFrame, 48 bytes, 34-bit element masks"]
    Script["InputScript generated by Tools/determinism_test.py"] --> Inject["Injected frame mode"]
    Frame --> Inject
    Inject --> Getters["UInputMan simulation getters read frames only; hardware state cleared"]
    Getters --> Sim["Simulation at 60 Hz; no real-time timers in simulation"]
    Sim --> Hash["DeterminismChecker::ComputeSimStateHash covers RNG, Lua states, MovableMan, activity, funds, roster, scene layers"]
    Hash --> Trace["-determinism-record trace or -determinism-verify trace"]
    Trace --> Desktop["Tools/determinism_test.py: headless and windowed, seeds, scripted inputs, jobs"]
    Trace --> AndroidH["Tools/determinism_android.ps1: adb debug APK, x86_64 and arm64-v8a, completion marker"]
    Desktop --> Gate["Release gate: Windows x64, Linux x64, Android x86_64, Android arm64-v8a"]
    AndroidH --> Gate
    Gate --> Crossplay["Crossplay blocked until recorded PASS in .context/DETERMINISM-GATE.md"]
```

### Simulation config and input frames

- **`SimConfig`** (`Source/System/SimConfig.h/.cpp`): frozen snapshot of every simulation-affecting setting for a match. Fields: `SeedOffset`, `AIUpdateInterval`, `NumberOfLuaStatesOverride`, `ForceImmediatePathingRequestCompletion`, `PathFinderGridNodeSize`, `SimTickRateHz` (fixed 60 Hz). `Normalize()`/`Validate()` clamp and check ranges; `Encode()`/`Decode()` use a fixed 22-byte little-endian layout (`c_EncodedSize = 22`); `FreezeForMatch()` applies a host config and rejects invalid ones.
- **Pre-init freeze:** `Main.cpp` calls `SimConfig::PrepareForLaunch()` after `SettingsMan::Initialize()` and before `LuaMan::Initialize()`; deterministic/scripted launches freeze the Lua state count to 4 and reseed the RNG with the frozen seed offset. `LuaMan::Initialize()` and `ActivityMan::StartActivity()` abort with a clear error if the active Lua state count or seed offset does not match. Normal single-player launches are unaffected.
- **Settings isolation:** settings that can affect simulation are never read from local `Settings.ini` during a networked match (DR-DET-6). `SimConfig::PersistenceGuard` restores raw host settings around `Settings.ini` writes so frozen values cannot be persisted.
- **`PlayerInputFrame`** (`Source/System/PlayerInputFrame.h/.cpp`): per-tick, integer-quantized input snapshot with an exactly 48-byte logical wire encoding, serialized field by field in little-endian order (no packed structs). Contents: held/pressed/released masks for 34 input elements (5 bytes each), int16-quantized move/aim/cursor/mouse delta (scale 32767), int32 absolute mouse position, wheel (1/16 tick), mouse button masks, six modifier bits, device class, digital aim speed (1/256). Public setters and decode validate masks against `c_MouseButtonMask`, `c_ModifierMask`, and the 34-bit element mask.
- **Injected input mode:** `UInputMan::SetInputFrameSource(InjectedFrames)` clears injected frames and all hardware keyboard/mouse/joystick state, makes mutating hardware calls no-ops, and serves all simulation-visible getters from frames (elements, analog move/aim/cursor, absolute mouse, mouse movement/buttons/wheel, player input device, digital aim speed, device-class queries, per-player modifiers). `InputScript` (`-input-script <path>`) is a bounded text parser that feeds frames by tick and slot; `Tools/determinism_test.py` generates deterministic scripts per scenario/seed.
- **Input caveats:** scancode-based keyboard getters (`KeyHeld`/`KeyPressed`/`KeyReleased`, `GetKeyboardButtonState`) reconstruct local mappings for menus, debug, and hardware compatibility only; simulation and Lua must read logical input elements (`GetInputElementState`, `ElementHeld`/`ElementPressed`/`ElementReleased`) from frames. Global `Flag*State()` modifiers use slot-0 semantics; use per-player `Flag*StateForPlayer()` helpers or frame modifier bits. `GetControlScheme()` returns the local mapping and is not a simulation input source.

### State hashing and traces

- `StateHasher` is a 64-bit FNV-1a accumulator; pointers are rejected. `DeterminismCheck`/`DeterminismCheckSimState` macros make checkpoints only when tracing is active.
- `DeterminismChecker::ComputeSimStateHash(bool includeSceneLayers)` is the single reusable hash used by trace checkpoints and (later) network checksums. It covers the simulation RNG, master and threaded Lua RNG states, `MovableMan` state, activity state/funds, the per-slot player roster (active/human/remote flags, team, local screen; never presentation-only color), and existing (lazily allocated) per-team unseen layers. Scene layers (terrain material and active-team unseen layers) are included at a lower rate in `CheckpointSimState`, every 60 sim updates.
- `SimConfig::HashState()` is handshake/metadata hashing only and is not currently called by `ComputeSimStateHash`; including it later is a protocol/format change.
- Trace launch arguments: `-determinism-record <file>`, `-determinism-verify <file>`, `-seed <n>`, `-input-script <path>`, `-headless`, `-sim-updates <count>`, `-activity <Type> <Activity> <Scene>`, `-save <name>`, `-quit-when-over`, `-completion-marker <path>` (Android harness), `-cout`, `-profile`, `-profile-report <path>`, `-profile-csv <path>`. A verifying run reports the first mismatching checkpoint (update, hash, label) and exits nonzero.
- `-headless -selftest` runs `SelfTest::Run()`: checks 16 exact player colors and names, lowest-free color and palette-safe marker indices, 16 player/16 team limits, local screen cap of 4, the local/remote slot model, and an `Activity` INI round-trip preserving 16 slots, remote flags, teams, funds, and names.

### Tools and harnesses

`Tools/determinism_test.py` (Python standard library only) runs scenarios headless by default, writes per-scenario settings copies with `ForceImmediatePathingRequestCompletion = 1` and `DisableCrashDialogs = 1`, and points the game at them with `CCCP_SETTINGSPATH`, leaving the user's settings untouched. It expects `Userdata/Settings.ini` and the built executable beside it; `scripts/build.ps1 -RunTests` creates a minimal `Userdata/Settings.ini` if needed.

| Flag | Meaning |
|---|---|
| `--exe <path>` | Game executable (default `Cortex Command.exe`) |
| `--seeds 0 1 2` | Seeds to run each scenario with (default `0`) |
| `--updates <n>` | Sim updates per scenario (default 1000, or until over with `--until-over`) |
| `--runs <n>` | Verifying runs against the recorded trace (default 2) |
| `--jobs <n>` | Scenarios to run at once |
| `--windowed` / `--verify-windowed` | Run windowed with audio and real-time pacing; also verify windowed against the recorded trace |
| `--scripted-inputs` | Generate a deterministic `-input-script` per scenario/seed in the trace directory |
| `--input-script <path>` | Use one InputScript for every scenario/seed |
| `--activity <Type> <Activity> <Scene>` | Scenario to run; repeatable (defaults: `GAScripted` "Dummy Assault" and "Decision Day") |
| `--save <name>` | Saved game to run; repeatable |
| `--until-over` | Stop once the Activity ends on its own |
| `--trace-dir <dir>` | Keep recorded traces instead of using a temp directory |
| `--timeout <s>` | Per-run timeout in seconds (default 1800) |

`Tools/determinism_android.ps1` runs the same generated input scripts over adb against a **debuggable** APK: `-Serial` (required), `-Abi x86_64|arm64-v8a`, `-Seeds`, `-Updates` (default 1500), `-InputScript`, `-ExpectedTrace` (optional cross-platform comparison), `-OutDir`, `-TimeoutSeconds` (default 900), `-Package`, `-Activity`, `-Apk`. It launches `CortexActivity` with `-determinism-record` and `-completion-marker`, waits for the native marker (content `ok`), pulls the trace, then runs a verify pass and fails on divergence, fatal crash, or marker mismatch.

Other tools: `Tools/ai_battle_benchmark.py` and `Tools/ai_duel_benchmark.py` for AI/performance benchmarks.

Gate commands: Windows uses `pwsh scripts/build.ps1 -Target Windows -Configuration Final -RunTests` plus `python Tools/determinism_test.py --seeds 0 1 2 --updates 1500 --verify-windowed --jobs 2 --scripted-inputs` and the `NetGameActivity "Net Test" "Net Test Arena"` scripted run; Linux uses the Meson build followed by `python Tools/determinism_test.py --exe build/CortexCommand ...` (with `xvfb-run -a` for windowed validation on headless runners); Android uses the debug APK and `pwsh Tools/determinism_android.ps1 -Serial <serial> -Abi x86_64 -Seeds 0 1 2` (then the same with `arm64-v8a`). Current results are recorded in `.context/DETERMINISM-GATE.md`; the cross-platform gate requires Windows headless + windowed, Linux headless + windowed, and Android x86_64 + arm64-v8a on-device/emulator runs with matching traces/hashes. Desktop runs measure headless vs windowed and same-platform repeatability; only the on-device harness proves Android parity.

### Determinism lessons and verification model

- Rendering/audio/frame pacing must never feed simulation: HUD/`AboveHUDPos` display state, audio playback, and real-time frame pacing are excluded from simulation state and hashes.
- Simulation uses sim ticks only; `Controller` cursor accel/release timers and `GameActivity` actor-select/game-over timers were converted to sim time. Real-time timers in pure drawing/UI code are allowed only when documented as non-simulation.
- Lua state count and seed are frozen before `LuaMan::Initialize()`; the vendored LuaJIT provides deterministic table iteration order for table/function/userdata keys (64-bit x86 and ARM) and deterministic JIT/GC compile points.
- Cross-platform bit-exact determinism is proven by traces, not assumed: compiler/architecture FP differences are real. A same-platform PASS is not a cross-platform PASS, and gates are never weakened to force a pass.
- There is **no unit-test framework** (no gtest/Catch2/doctest, no `meson test` targets). Verification consists of compilation on each target, the `-headless -selftest` self-test, determinism traces, independent review, and targeted manual/emulator smoke tests (including touch + soft-keyboard checks for UI changes).

## Data, mods, and scenarios

```mermaid
flowchart TD
    Data["Data/ with 23 official .rte modules"] --> Index["Module Index.ini include trees"]
    Mods["Mods/ and Userdata/ modules"] --> Index
    Index --> Load["PresetMan::LoadDataModule and LoadAllDataModules"]
    Load --> Presets["Entities, scenes, activities, Lua scripts"]
    Load --> Manifest["ModManifest canonical SHA-256 digest, planned Phase 8"]
    Manifest --> Handshake["Handshake manifest digest verification"]
    Handshake --> Mismatch["Mismatch UI with typed reason and diff summary, planned"]
    Mismatch --> Consent{"Explicit per-session client consent?"}
    Consent -->|Decline| Nothing["No files written"]
    Consent -->|Accept| Stage["TCP chunk transfer to Mods/.staging/session, planned"]
    Stage --> Checks["Reject absolute, .., symlink, case collision; enforce limits; SHA-256 per chunk and file"]
    Checks --> Install["Atomic install to Mods/module only after full verification"]
    Install --> Enable["Enable mods, refresh manifest; reload or restart and rejoin"]
    Official["Official Data/ is never written; existing mods need per-module overwrite consent"]
```

- **Official data:** 23 `.rte` modules live under `Data/` (`Base.rte` plus content modules such as `Coalition.rte`, `Browncoats.rte`, `Dummy.rte`, `Imperatus.rte`, `Missions.rte`, `Ronin.rte`, `Techion.rte`, and others). Modules are directories with an `Index.ini` include tree; there is no global `Data/Index.ini`. `PresetMan` loads modules before gameplay: official modules first, then user mods.
- **User content:** `Mods/` holds third-party `.rte` modules and `Userdata/` holds runtime settings (`Userdata/Settings.ini`) and saves/user modules (`UserScenes.rte`, `UserSavedGames.rte`, `UserSavesConquest.rte`). Both directories are ignored by Git; save files are compressed `.ccsave` (zip) files.
- **Scenarios and activities:** `GAScripted` Lua-driven activity presets (for example "Dummy Assault", "Decision Day", "AI Battle"), `GameActivity`-derived presets, editor activities (Actor/Area/Assembly/Gib/Scene editors), and the offline `NetGameActivity` "Net Test" preset on "Net Test Arena". `Activity::GetNetworkCompatible()` (`NetworkCompatible` INI property, default false) marks presets eligible for networked play; `NetGameActivity` sets it true, while the "Net Test" preset has `ShowInMenus = 0` and is launched via `-activity NetGameActivity "Net Test" "Net Test Arena"`.
- **Mod management:** `ModManagerGUI` toggles enabled/disabled modules and global scripts through `SettingsMan`; official modules cannot be disabled.
- **Mod/script sync (planned, Phase 8):** `ModManifest` computes a canonical SHA-256 digest over active non-userdata modules from sorted module-relative paths and file bytes/lengths; the digest is carried in the handshake and replaces the Phase 4 placeholder. Mismatches show a per-peer summary and typed reason. Sync is explicit opt-in per session: the client sees the offered file list and sizes and accepts or declines; files transfer over TCP to `Mods/.staging/<session>/`, with absolute paths, `..`, drive/UNC paths, symlinks/reparse points, and case-insensitive path collisions rejected; per-file/total/count/chunk limits enforced; SHA-256 verified per chunk and per file; install is atomic to `Mods/<module>` only after full verification. Official `Data/` is never written and existing modules with different content need explicit per-module overwrite consent. After install, synced mods are enabled and the manifest refreshed; if in-process reload is not proven safe, the fallback is restart and rejoin. `ModManifest` is a reviewed vendored SHA-256 implementation (no custom crypto); the APK's `asset_manifest.txt` is only an asset-extraction identity and is never used as the network manifest.
- **Lua:** bindings use LuaBridge3 with the vendored LuaJIT 2.1; new multiplayer APIs are additive and deterministic, and client Lua is untrusted and never authoritative for session or match state.

## Audio

Current audio uses the **miniaudio 0.11.26 + stb_vorbis 1.25** backend (public domain / MIT-0 and public domain / MIT; vendored under `external/sources/`, licenses in `Licences/miniaudio.txt` and `Licences/stb_vorbis.txt`) through `AudioMan`, `Source/System/Audio/` (`AudioEngine`, `AudioClip`, `AudioChannel`, `AudioDsp`, `AudioVoiceManager`), `SoundContainer`, `SoundSet`, `ContentFile`, and `MusicMan`:

- Open-source backend: FMOD is removed (no `fmod.dll`, `libfmod*`, or `fmod.jar` is shipped or required on any platform); no prebuilt proprietary libraries are shipped; miniaudio selects WASAPI/WinMM (Windows), ALSA/PulseAudio (Linux), CoreAudio (macOS), and AAudio/OpenSL ES (Android).
- Mix structure: `SFX`, `UI`, and `Music` buses routed into `Master`; per-channel volume, mute, pitch, panning, loop counts, pause, and sample-accurate fades via miniaudio's fader; `END` callback dispatch; fully decoded shared clip cache keyed by path. The first-pass backend stores compressor/limiter/lowpass DSP parameters and implements 3D attenuation/panning manually in `AudioMan`; custom miniaudio node-graph DSP processing (SFX compressor, master limiter, music muffle low-pass, per-channel distance low-pass) is not yet applied to mixed samples and is recorded as a parity item (see `CHANGELOG.md`).
- Spatial audio: 3D attenuation with per-sound attenuation start distance and maximum audible distance, distance low-pass frequency computation, multi-listener support for split-screen, and per-sound panning overrides. Limits: `c_MaxSoftwareChannels = 128` real voices, `c_MaxVirtualChannels = 1024` virtual voices, `c_MaxPlayingSoundsPerContainer = 128`. Virtual voices advance with engine updates and release their slots when they finish or are stopped, but are not promoted to real voices and there is no priority-based voice stealing yet.
- Music: `MusicMan` with `DynamicSong`/`DynamicSongSection` presets provides horizontal dynamic sequencing (`PlayDynamicSong`, `SetNextDynamicSongSection`, `CyclePlayingSoundContainers`, `PlayInterruptingMusic`/`EndInterruptingMusic`, `EndDynamicMusic`, `ResetMusicState`); the pause menu muffles music. Tracks live under `Data/Base.rte/Music/` (`Chris Jensen`, `dBSoundworks`, `Half-Life`, `Hubnester`, `New`, `Watts`); new tracks were added and compressed as OGG in `Data/Base.rte/Music/New/`.
- Formats: WAV, FLAC, MP3 (miniaudio built-in decoders) and OGG/Vorbis (stb_vorbis); all clips are fully decoded synchronously to stereo 48 kHz float PCM in memory (the ContentFile `asyncLoading` flag is accepted for API compatibility but decoding is synchronous). `Constants.h` lists `.wav`, `.ogg`, `.flac` as the primary ContentFile audio extensions.
- Known parity follow-ups (no full FMOD parity is claimed): `Tools/audio_backend_test.py` with FMOD reference captures/golden comparison (`Tools/audio_reference/`), memory/performance measurements for the decoded clip cache, custom node-graph DSP processing, asynchronous decoding, and priority-based voice stealing; `-headless -selftest` audio checks and determinism traces are the current verification coverage.
- Audio playback must never feed simulation; `-headless` initializes the engine with miniaudio's `noDevice` mode but disables offline PCM rendering: `AudioMan::Update` advances every channel (real and virtual) with deterministic 60 Hz software timing (800 frames = 1/60 s at 48 kHz per update), tracking pitch, loop counts, fades, pause/stop/detach, and end detection without calling `ma_engine_read_pcm_frames` or feeding simulation state. This avoids a miniaudio node-graph offline-render busy-hang on long runs while keeping deterministic playback lifecycle. In this headless software-timed mode, real-kind channels are still voice-manager-accounted as real voices but do not create native `ma_audio_buffer`/`ma_sound` nodes attached to bus groups (avoiding miniaudio node detach/uninit issues at shutdown); they advance purely through software-timed state. Standalone offline rendering still exists for `-headless -selftest` (the engine's `Initialize(useNullDevice, renderOffline)` defaults to `renderOffline = true`, so selftest B1 renders PCM and checks peak output and creates native sounds; `AudioMan` headless passes `renderOffline = false`). Device mode on desktop/Android is unchanged (real miniaudio render thread and native sound nodes). `-headless -selftest` includes audio backend checks (decode, buses, listener-independent bus/channel output, voice manager limits, virtual voice retirement, fades/END, DSP parameter setup, and software-timed headless channel lifecycles).

| Area | Implementation |
|---|---|
| Backend | Vendored miniaudio 0.11.26 (public domain / MIT-0), vendored stb_vorbis 1.25 (public domain / MIT) |
| Platforms | AAudio/OpenSL ES (Android), WASAPI/WinMM (Windows), ALSA/PulseAudio (Linux), CoreAudio (macOS) |
| Decoding | Built-in WAV/FLAC/MP3 decoders, OGG via stb_vorbis; decoded f32 stereo 48 kHz clip cache |
| Mixing | 3 bus groups + master, channel handles, fades/END callbacks, voice manager (128 real / 1024 virtual), manual 3D attenuation/panning |
| Distribution | No proprietary audio dependencies; official F-Droid inclusion is no longer blocked by audio licensing, though an F-Droid build recipe is still required |

## Build and development

```mermaid
flowchart LR
    Entry["scripts/build.ps1"] --> Win["Windows: MSBuild RTEA.sln Final"]
    Win --> Zip["CortexCommand-Windows.zip with Cortex Command.exe, Data/, LICENSE"]
    Entry --> Android["Android: scripts/build-android.ps1"]
    Android --> SDL3["SDL3 CMake build per ABI"]
    SDL3 --> MesonA["Meson cross-build arm64-v8a and x86_64 to libmain.so"]
    MesonA --> Gradle["Gradle assembleDebug or assembleRelease, release signing fail-closed"]
    Gradle --> APK["CortexCommand-Android.apk or debug APK"]
    Entry --> Linux["Linux and macOS via Meson"]
    Linux --> LinuxTar["CI linux job: CortexCommand-Linux-<version>.tar.gz with CortexCommand, filtered Data/, LICENSE"]
    Zip --> Dist["dist/ plus sorted SHA256SUMS.txt"]
    APK --> Dist
    LinuxTar --> Dist
    CI["ci.yml, meson.yml, msbuild.yml, clang-format.yml"] --> Entry
    Tag["v* tag or dispatch create_release=true"] --> Rel["multiplatform-release.yml single publisher"]
    Rel --> Dist
    Dist --> Release["GitHub Release with Windows zip, Linux tar.gz, Android APK, SHA256SUMS.txt"]
    Rel --> Fdroid["fdroid job: fdroidserver 2.4.6 + GitHub Pages Actions (self-hosted F-Droid repo)"]
    Fdroid -.-> PlanFdroid["Planned: official F-Droid source build recipe (audio licensing unblocked by card 12)"]
```

`scripts/build.ps1` is the single build entry point; Android delegates to `scripts/build-android.ps1`. Artifacts and a sorted `dist/SHA256SUMS.txt` are written to `dist/` (ignored by Git).

| Purpose | Command |
|---|---|
| Windows release build + zip | `pwsh scripts/build.ps1 -Target Windows -Configuration Final` |
| Windows build + baseline determinism (`Tools/determinism_test.py --exe <exe> --updates 1000 --seeds 0 --jobs 2 --scripted-inputs`) | `pwsh scripts/build.ps1 -Target Windows -Configuration Final -RunTests` |
| Android debug APK, both ABIs | `pwsh scripts/build.ps1 -Target Android -Task assembleDebug -Abi arm64-v8a,x86_64` |
| Android signed release APK | `pwsh scripts/build.ps1 -Target Android -Task assembleRelease -Abi arm64-v8a,x86_64` (requires signing env) |
| Windows zip + signed Android release APK + checksums | `pwsh scripts/build.ps1 -Target All -Configuration Final -Task assembleRelease` |
| Linux / macOS Meson build | `pwsh scripts/build.ps1 -Target Linux` / `-Target MacOS` |
| Linux direct Meson (release workflow) | `meson setup --buildtype=release -Ddebug_type=release -Db_lto=false -Db_pch=false build-linux` then `meson compile -C build-linux` (the release workflow packages `CortexCommand-Linux-<version>.tar.gz`; `ci.yml` uses `build`) |
| Headless self-test (Windows) | `$p = Start-Process -FilePath "./Cortex Command.exe" -ArgumentList @('-headless','-selftest') -Wait -PassThru; $p.ExitCode` |

`scripts/build.ps1` parameters: `-Target Windows|Android|All|Linux|MacOS`, `-Configuration Final|Debug Release|Debug Minimal|Debug Full|Profiling`, `-Task assembleDebug|assembleRelease|bundleRelease`, `-Abi arm64-v8a,x86_64` (or a comma-separated list), `-RunTests`, and `-DistDir dist` (`-OutputDir` alias). Windows packaging stages `Cortex Command.exe`, `LICENSE`, and the `Data/` tree into `CortexCommand-Windows.zip`. Android artifacts are copied as `CortexCommand-Android-debug.apk`, `CortexCommand-Android.apk`, or `CortexCommand-Android.aab`.

### Android release signing

Release tasks (`assembleRelease`, `bundleRelease`, and Gradle release tasks) fail closed unless all four environment variables are set:

| Local environment variable | CI secret (`multiplatform-release.yml`) |
|---|---|
| `CCCP_ANDROID_KEYSTORE_PATH` | `ANDROID_KEYSTORE_BASE64` (decoded to a temp keystore, deleted in `if: always()`) |
| `CCCP_ANDROID_KEYSTORE_PASSWORD` | `ANDROID_KEYSTORE_PASSWORD` |
| `CCCP_ANDROID_KEY_ALIAS` | `ANDROID_KEY_ALIAS` |
| `CCCP_ANDROID_KEY_PASSWORD` | `ANDROID_KEY_PASSWORD` |

Optional `CCCP_VERSION_NAME` and `CCCP_VERSION_CODE` override Android `versionName` and `versionCode` (defaults `7.1.0` and `1`). `CCCP_VERSION_CODE` must be a positive integer; an invalid value fails configuration. Debug tasks (`assembleDebug`) need no signing variables. Never commit keystores or print secret values.

### CI workflows

| Workflow | Role |
|---|---|
| `ci.yml` | Top-level CI: calls `clang-format.yml`, `meson.yml`, `msbuild.yml`; runs the Windows determinism job (`scripts/build.ps1 -RunTests` plus extended scripted/windowed suite) and `determinism-linux` (Ubuntu Meson build + scripted/windowed suite under `xvfb-run`). Triggers: pushes to `development`, pull requests, merge queue, manual dispatch, weekly schedule |
| `meson.yml` | Linux, macOS (ARM64 and x86_64 via osxcross), and Windows (Meson `--vsenv`) builds; artifact upload on dispatch |
| `msbuild.yml` | Windows MSBuild builds for `Final`, `Debug Release`, `Debug Minimal`, `Debug Full`; artifact upload on dispatch |
| `clang-format.yml` | clang-format 17 gate over `Source` and `Data/Base.rte/Shaders` (excluding `Source/System/{Base64,BitMask,glad,MicroPather,Semver200,StackWalker}`), plus trailing-newline check via `.github/scripts/add-eol.sh`; fails on diff |
| `multiplatform-release.yml` | The only release publisher: Windows zip, Linux tar.gz, signed Android APK, `SHA256SUMS.txt`, GitHub Release, and the fail-closed self-hosted F-Droid GitHub Pages Actions publisher; see [Release and distribution](#release-and-distribution) |

Legacy `release.yaml` and `nightly.yaml` remain in `.github/workflows/` but are not release publishers; only `multiplatform-release.yml` creates releases or tags.

### Windows (MSVC x64)

- Requirements: Visual Studio 2019 (>= 16.10) or 2022 with MSBuild and the x64 C++20 toolset (v142/v143/v145); x64 only. Configurations: `Final` (`Cortex Command.exe`), `Debug Release` (`Cortex Command.debug.release.exe`), `Debug Minimal` (`Cortex Command.debug.minimal.exe`), `Debug Full` (`Cortex Command.debug.full.exe`), `Profiling` (`Cortex Command.profiling.exe`). Compiler flags include `/fp:precise /arch:SSE2`.
- Build: `pwsh scripts/build.ps1 -Target Windows -Configuration Final` (finds MSBuild via `PATH`, `vswhere`, or standard install paths) or open `RTEA.sln` in Visual Studio. No external runtime DLL needs to be copied beside the executable.
- Added or removed source files must be registered in both `RTEA.vcxproj`/`RTEA.vcxproj.filters` and the `Source/*/meson.build` files.

### Android

Toolchain pins: Android SDK platform `platforms;android-37.0` (`compileSdk = 37`, `compileSdkMinor = 0`), build-tools `36.0.0`, NDK `30.0.16248370`, CMake `3.31.6` (SDK package), Java 21 (`Temurin` in CI; Gradle source/target 17), Meson >= 1.6, Ninja, and Python on `PATH`, PowerShell 7 (`pwsh`). App: `applicationId`/namespace `com.cortexcommand.android`, `minSdk 24`, `targetSdk 36`, ABIs `arm64-v8a` and `x86_64`, Gradle AGP 9.0.1. `scripts/build-android.ps1` parameters: `-Abi` (default `x86_64`), `-Task` (default `assembleDebug`), `-SdkDir`, `-NdkDir`, `-JavaHome`, `-VersionName`, `-VersionCode`, `-SkipGradle`.

Per ABI, `scripts/build-android.ps1` builds SDL3 shared with CMake + Ninja from `external/sources/SDL3-3.2.10`, generates a Meson cross file (`x86_64-linux-android24` / `aarch64-linux-android24`), cross-builds the game with Meson to `libmain.so`, collects `libmain.so`, `libSDL3.so`, and `libc++_shared.so` into `build-android/jniLibs/<abi>`, then runs Gradle. The APK packages `Data/` as assets with an `asset_manifest.txt`; on first launch (or asset version change) `AndroidStorage` extracts them into app private storage and changes into that directory. Output: `android/app/build/outputs/apk/<variant>/`; install with `adb install -r <apk>`.

Android runtime notes: menus use touch-as-mouse with enlarged hit targets, drag scrolling, and no cursor; gameplay shows a dual-stick overlay with buttons for pie menu, fire, jump, prone, reload, weapon swap, pickup/drop, actor switching, and pause, with an auto-fire trigger when an enemy is under the aim reticle; the app is landscape-locked; settings have Display, Audio, Controls, and Gameplay tabs (touch size, opacity, aim sensitivity, dead stick zone, auto-fire, left-handed mirrored layout); UI renders at native resolution with the bundled Inter font; desktop-only features (gamepads, remapping tabs, local split-screen P2-P4 setup, game editors, window/fullscreen/multi-display settings) are hidden or replaced; the Android back button/gesture acts as Escape.

### Linux and macOS (Meson)

Requirements: Meson >= 1.6, Ninja, OpenGL, `flac`, `minizip`, `tbb`, `liblz4` >= 1.9, `libpng`, and GCC >= 13 (`gcc`/`g++`; clang is unsupported). LuaJIT is always built from `external/sources/LuaJIT-2.1` because the game relies on its deterministic table ordering; a system LuaJIT is not used. SDL3 3.2.10 is built from `external/sources` on Linux and taken as a system `sdl3` dependency on macOS; SDL3_image, allegro 4.4.3.1-custom, LuaJIT, Tracy, and RakNet (legacy, uncompiled) are subprojects under `external/sources`. CI's `determinism-linux` job lists the apt packages used on Ubuntu runners.

```bash
meson setup build --buildtype=release -Ddebug_type=release -Db_lto=false -Db_pch=false
meson compile -C build
./build/CortexCommand
```

- No external audio library is needed at runtime: miniaudio and stb_vorbis are compiled into the executable from vendored sources under `external/sources/`. Meson options include `debug_type` (`full`/`minimal`/`release`), `tracy_enable`, `install_data`, `sane_warnings`, `use_prebuilt_libraries` (see `meson_options.txt`).
- Linux release archive: the `linux` job in `multiplatform-release.yml` builds with the exact flags above and stages `CortexCommand-Linux-<version>/` containing `CortexCommand`, `Data/` (filtered like the Windows zip: no `Userdata/`, `Screenshots/`, `*.log`, `AbortScreen.*`, `.DS_Store`, `Thumbs.db`, `desktop.ini`), and `LICENSE`. Before creating the tar, the job smoke-runs the staged binary from its staged directory with `xvfb-run -a ./CortexCommand -headless -selftest` and cleans up any runtime files it writes; tar verification also checks the executable bit on `CortexCommand` and rejects proprietary audio artifacts. Run it with:
  ```bash
  tar -xzf CortexCommand-Linux-<version>.tar.gz
  cd CortexCommand-Linux-<version>
  ./CortexCommand
  ```
  Runtime system packages mirror the CI apt dependencies (Allegro 4, loadpng, FLAC++, `luajit-5.1-dev` (LuaJIT apt package used by CI; the game links the vendored LuaJIT 2.1), Lua 5.2, minizip, LZ4, libpng++, X11, TBB, SDL2, SDL2_image, OpenGL); audio is built in from vendored miniaudio/stb_vorbis.
- macOS dependencies: Xcode or Command Line Tools, a package manager (`brew`), GCC 13 toolchain (`env CC=gcc-13 CXX=g++-13 meson setup build`), and `dylibbundler` only for `meson install`.
- WSL: the Linux build can run on Windows under WSL2 (tested with Ubuntu 22.04) directly from the mounted Windows filesystem (`/mnt/c/...`) using the same Meson commands.
- Linux determinism: `python Tools/determinism_test.py --exe build/CortexCommand --seeds 0 1 2 --updates 1500 --verify-windowed --jobs 2 --scripted-inputs`; use `xvfb-run -a` on a headless runner.

### Debugging with VS Code

The repository includes `.vscode` launch configurations that build and debug with either MSBuild (Windows only, MSBuild on `PATH`) or Meson (all platforms; install the Meson editor extension and run the provided `Setup Meson` task; on Windows use Visual Studio 2022 C++ Build Tools `MSVC v143`; on macOS install `lldb`). The C/C++ Extension Pack is required. Configurations run pre-launch build tasks and cover Release and the debug modes.

### Troubleshooting and repository notes

- **No audio output:** the miniaudio backend runtime-loads the OS audio libraries (WASAPI/WinMM, ALSA/PulseAudio, CoreAudio, AAudio/OpenSL ES); check that a valid output device is available and that `AudioMan` initialized (`-headless` intentionally opens no output device and advances audio channels with software timing instead of rendering PCM).
- **`LNK1104: cannot open file 'Cortex Command.exe'`:** the executable is locked by a running game or another build; close the game or coordinate before retrying. Do not kill unrelated processes blindly.
- **Gradle output appears to hang:** the Gradle daemon can keep pipes open after completion; `scripts/build-android.ps1` invokes Gradle with `--no-daemon --console=plain` so the wrapper exits with the build. For direct `gradlew` invocations, redirect output to a file or use Python `subprocess`, and check the exit code and `android/app/build/outputs` artifacts.
- **PowerShell `&` on `Cortex Command*.exe` returns immediately:** the game is a GUI-subsystem executable; use `Start-Process -Wait -PassThru` and inspect `$proc.ExitCode`, or Python `subprocess.run`.
- **No `Data/Index.ini`:** module roots are `Data/<Module>.rte/Index.ini` (for example `Data/Base.rte/Index.ini`). `Userdata/Settings.ini` is generated at runtime, ignored by Git, and expected by the determinism harness; `CCCP_SETTINGSPATH` overrides its location for tests.
- **Formatting:** match `.clang-format` exactly (4-column indent via `UseTab: ForIndentation`, attached braces, column limit 0, pointer alignment left, namespaces indented, `SortIncludes: false`). CI runs clang-format 17 and a trailing-newline check; format changed C++ files before committing.
- **Worktree hygiene:** `.context/sessions/` is private and never staged; build outputs (`build*`, `build-android/`, `dist/`, `_Bin/`, `android/build/`, `android/app/build/`), `Userdata/`, `Mods/`, logs, and binaries are ignored and must not be committed.
- **Build-system drift:** missing files in `Source/*/meson.build` or `RTEA.vcxproj` cause link errors or Android failures; verify both builds after adding or removing sources.

## Release and distribution

- **Versioning:** strict SemVer `MAJOR.MINOR.PATCH` for source and runtime with prerelease suffixes `-alpha.N`, `-beta.N`, `-rc.N` reserved for release tags; current version `7.1.0`. Source of truth is `Source/System/GameVersion.h` (`c_VersionString`), which must stay strict `X.Y.Z` (prerelease/`-dev` suffixes are rejected at runtime; `meson.build` may carry `X.Y.Z-dev` between releases). `pwsh scripts/version.ps1` owns version syncing across `Source/System/GameVersion.h`, `android/app/build.gradle.kts` (default `versionName` only; never `versionCode`), `meson.build`, `README.md` (badge, table, Android defaults, this bullet), and `CHANGELOG.md` (Keep a Changelog): `show`, `check [-Tag vX.Y.Z]`, `bump major|minor|patch`, `release X.Y.Z`, `set X.Y.Z [-MesonRelease]`, with `-DryRun` on mutating commands; `bump`/`release` promote `[Unreleased]` to `[X.Y.Z] - YYYY-MM-DD` and add a fresh `[Unreleased]`. CI and release workflows run `check` (`multiplatform-release.yml` validates `-Tag` against `GameVersion.h` before building). Release tags are `vX.Y.Z`; published tags and releases are immutable.
- **Single publisher:** `.github/workflows/multiplatform-release.yml` publishes on pushes of `v*` tags or manual dispatch with `create_release=true` (optional `tag` input). It refuses to publish if an existing tag points at a different commit or a release already exists, and creates new tags at the built commit for dispatch runs. No other workflow creates releases or moves tags.
- **Android version fields:** `versionName` comes from the release tag (without `v`) or `GameVersion.h`; `versionCode` is `git rev-list --count HEAD` (positive, monotonically increasing because history is never squashed/rewritten for releases).
- **Artifacts:** `CortexCommand-Windows.zip` (contains `Cortex Command.exe`, the full `Data/` tree, and `LICENSE`), `CortexCommand-Linux-<version>.tar.gz` (x86_64; contains `CortexCommand`, filtered `Data/`, and `LICENSE`), `CortexCommand-Android.apk` (`arm64-v8a` + `x86_64`, release-signed), and `SHA256SUMS.txt`. The Windows job runs `scripts/build.ps1 -Target Windows -Configuration Final -RunTests` and verifies zip entries; the Linux job builds with Meson (`--buildtype=release -Ddebug_type=release -Db_lto=false -Db_pch=false`), smoke-runs the staged binary with `xvfb-run -a ./CortexCommand -headless -selftest` before creating the tar, and verifies required/forbidden tar entries (including no proprietary audio artifacts) and the executable bit; the Android job verifies the APK signature is not the Android Debug certificate, checks `versionName`/`versionCode`, and confirms both ABI `libmain.so` entries before upload; the `package` job writes and verifies sorted `SHA256SUMS.txt` covering all three artifacts; the `release` job attaches all three archives plus `SHA256SUMS.txt` to the GitHub Release.
- **Fail-closed signing:** release builds without all four `CCCP_ANDROID_*` variables fail; the CI workflow maps repository secrets to those variables, decodes the keystore to a temporary file, and deletes it in an `if: always()` step. Debug signing is rejected by the release workflow.
- **Release gates:** no release when required builds, tests, or determinism/self-test gates fail. Cross-platform determinism is a release gate; current status is NOT PASSED (see [Status](#status)).
- **Self-hosted F-Droid repository (implemented, not yet verified by a live release run):** after a successful stable `vX.Y.Z` release, the fail-closed `fdroid` job in `multiplatform-release.yml` runs pinned `fdroidserver==2.4.6` from a temporary virtualenv (`fdroid update --verbose --delete-unknown --rename-apks`, no Docker) and deploys a self-contained GitHub Pages Actions artifact containing `.nojekyll` and `fdroid/repo/` only (`actions/configure-pages@v5`, `actions/upload-pages-artifact@v3`, `actions/deploy-pages@v4`; permissions `contents: read`, `pages: write`, `id-token: write`; environment `github-pages`). There is no `gh-pages` branch, no git commit, and no git push. Each release publishes a fresh single-release repository with only the current stable APK; there is no archive endpoint, and older APKs remain GitHub Release assets. The repo URL is `https://egorkonstrukt.github.io/Cortex-Command-Multiplatform/fdroid/repo`; enable GitHub Pages via **Settings -> Pages -> Build and deployment -> Source: GitHub Actions**. Add the URL in the F-Droid client via **Settings -> Repositories -> Add repository**. A preflight guard fails closed if the APK exceeds 900 MiB or the projected/final Pages artifact exceeds 950 MiB (the ~488 MB APK exceeds GitHub's 100 MB git file limit, hence the git-free Pages artifact deployment; the GitHub Pages site limit is ~1 GiB). The job uses a separate repository signing keystore from CI secrets `FDROID_REPO_KEYSTORE_BASE64`, `FDROID_REPO_KEYSTORE_PASSWORD`, and `FDROID_REPO_KEY_PASSWORD` (alias `fdroidrepo`, configured in `fdroid/config.yml`), decodes it with `umask 077` to `$RUNNER_TEMP/fdroid-repo.keystore` (`chmod 600`), never copies it into the workspace or `pages/`, fails closed if any secret is missing, pins `AllowedAPKSigningKeys` to the release APK certificate SHA-256, verifies `index.xml`/`index.jar`/`index-v1.json`/`index-v1.jar`/`index-v2.json`/`entry.json`/`entry.jar` with `jarsigner -verify` (every archive must exit 0 and not be unsigned; `entry.jar` must report `jar verified.`; known benign self-signed-key/invalid-chain/no-timestamp/POSIX-attribute/`internal inconsistencies`/`JarInputStream` warnings are tolerated, and the OpenJDK 21 weak-algorithm notice is additionally accepted only for fdroidserver 2.4.6's legacy SHA-1 `index.jar`/`index-v1.jar`; any error or unknown warning fails) and `.github/scripts/verify_fdroid_repo.py` (fails on non-object JSON, missing `suggestedVersionCode`, signer only in comments, missing `.nojekyll`, keystores including `.p12`, `repo/status` present, or unexpected Pages layout), and deletes the temporary keystore in `if: always()`. Prerelease tags matching a case-insensitive `-alpha`/`-beta`/`-rc` suffix with an optional numeric part (`-rc`, `-rc1`, `-RC.1`) skip publication with a notice. The repository is self-hosted and is not official F-Droid. See `fdroid/README.md` and `docs/fdroid/INCLUSION-NOTES.md`.
- **Official F-Droid:** the proprietary audio blocker was removed by card 12 (miniaudio/stb_vorbis are open source and no proprietary libraries are bundled). Official inclusion still requires `fdroiddata` metadata and a build recipe that reproduces the APK with `versionCode` derived from commit count (`git rev-list --count HEAD`), plus project owner approval before submitting. No F-Droid badge or official availability claim is made here.

## Repository layout

```text
Source/                 C++20 engine (Main.cpp, System, Entities, Managers, Activities, Menus, GUI, Lua, Renderer)
Data/                   23 official .rte modules (Base.rte, content modules, music, scenes, GUIs, Lua)
Mods/                   Third-party .rte mods (runtime, ignored)
Userdata/               Runtime Settings.ini and user saves (ignored)
android/                Gradle AGP project, Java SDL3 layer, manifest, resources
external/               sources/ vendored libs (SDL3, SDL3_image, LuaJIT, allegro custom, minizip-ng, zlib-ng,
                        libpng, lz4, tracy, miniaudio, stb_vorbis, RakNet reference); lib/ legacy lib dirs
scripts/                build.ps1, build-android.ps1
fdroid/                 Self-hosted F-Droid repo config, metadata template, and README
fastlane/metadata/android/  en-US store metadata (title, descriptions, changelog fallback, icon, feature graphic, phone screenshots)
docs/fdroid/            F-Droid inclusion notes (post-card-12 checklist, Pages Actions/limits)
Tools/                  determinism_test.py, determinism_android.ps1, ai_battle_benchmark.py, ai_duel_benchmark.py
plan/                   Plan board cards: draft/, in-progress/, qa/, complete/ and README.md
.context/               DESIGN-RULES.md, DETERMINISM-GATE.md, private sessions/ (never committed)
.github/                workflows/, actions/, scripts/ (verify_fdroid_repo.py), ISSUE_TEMPLATE/, CODEOWNERS
Documentation/          Doxygen, parser docs, AI/performance notes
Resources/, Licences/   Credits.h and other resources; third-party license texts
RTEA.sln / RTEA.vcxproj / RTEA.common.props    MSVC build
meson.build / meson_options.txt / meson_osxcross.txt   Meson build
AGENTS.md               Agent operating manual (build/test commands, invariants, git/version policy)
README.md               This file
CHANGELOG.md            Keep a Changelog history
LICENSE                 GNU AGPL v3
```

## Contributing and credits

- **Operating manual:** read `AGENTS.md` before changing code. It defines the build/test commands, hard invariants, module boundaries, commit/push policy (autonomous commits and pushes for verified work, Conventional Commits, no force-push, no secrets, stage only task-related paths), SemVer and release rules, and the plan board workflow.
- **Normative architecture:** `.context/DESIGN-RULES.md` (approved 2026-12-30) contains DR-NET-1..12, DR-SEC-1..2, DR-DET-1..6, DR-UI-1..5, DR-BLD-1..5, and DR-CODE-1..4. `.context/DETERMINISM-GATE.md` records the cross-platform gate status and evidence. `plan/` tracks phase cards (card lifecycle: `draft -> in-progress -> qa -> complete`); `plan/README.md` documents board conventions. Do not hand-edit plan cards or change normative rules without approval.
- **Workflow:** implement one card/phase at a time with surgical, additive, reversible changes; register new/removed sources in both `RTEA.vcxproj` (plus `.filters`) and `Source/*/meson.build`; run builds, self-test, and determinism coverage appropriate to the change; get independent review (security review for net/mod/crypto/untrusted input); update docs, changelog, and version files in the same change; commit and push verified work yourself per `AGENTS.md`; ask for plan-writer to move cards.
- **Issues and releases (this fork):** use the issue tracker and GitHub Releases at [EgorKonstrukt/Cortex-Command-Multiplatform](https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform/releases). Do not use upstream CCCP downloads as this fork's releases.
- **CCCP community resources (upstream):** [Cortex Command Community Project repository](https://github.com/cortex-command-community/Cortex-Command-Community-Project), [CCCP wiki](https://github.com/cortex-command-community/Cortex-Command-Community-Project/wiki), [CCCP Discord](https://discord.gg/TSU6StNQUG), and the [CCCP mod portal](https://cccp.mod.io).
- **License:** GNU Affero General Public License v3.0; see `LICENSE`. All new code must be AGPL-compatible.
- **Credits:** project creator and maintainer Zarrakun (EgorKonstrukt). Based on the Cortex Command Community Project; original Cortex Command by Data Realms (game design, engine and physics programming, art direction, project coordination by Daniel "Data" Tabar, with the Data Realms team). Full in-game credits are in `Resources/Credits.h`. Third-party technology includes SDL3, SDL3_image, LuaJIT, Allegro (custom 4.4.3.1 fork), miniaudio (public domain / MIT-0), stb_vorbis (public domain / MIT), ImGui, raylib rlgl, Tracy, LZ4, libpng, zlib-ng, minizip-ng, TBB, FLAC, and LuaBridge3; RakNet sources remain only as excluded legacy reference.
- **Music:** original soundtrack contributions from Hubnester Industries, dB Soundworks, Michael Watts (Encore Music), and other credited artists; new tracks in `Data/Base.rte/Music/New/` were added and compressed as OGG. See `Resources/Credits.h` for the full attribution list.

## Known limitations

- **No networked multiplayer yet:** no lobby, transport, lockstep gameplay, chat, or mod sync exists; all of that is Phases 4-10 (cards in `plan/draft/`). `NetGameActivity` is an offline 16-slot runner.
- **Cross-platform determinism gate not passed:** Windows x64 passed headless + windowed round-2 runs and the Android `x86_64` emulator harness passed seed 0 (emulator + Windows evidence only); Linux x64 and Android on-device runs (including `arm64-v8a`) are NOT RUN. Crossplay is blocked until all required runs pass and are recorded. Plan card 3 is in `qa` (Windows build/self-test/determinism and Android `assembleDebug` recorded PASS).
- **Audio backend parity (card 12 first pass):** the miniaudio/stb_vorbis backend replaces the proprietary audio engine and preserves public APIs/INI/Lua semantics, but some advanced processing is simplified: compressor/limiter/music-muffle/distance-lowpass DSP parameters are stored but custom node-graph DSP processing is not yet applied to mixed samples; clips decode synchronously (the `asyncLoading` flag is accepted but ignored); virtual voices are counted but not promoted/realized as hardware voices; 3D attenuation/panning is computed manually in `AudioMan`. Tracked for follow-up parity work.
- **Release pipeline scope:** `multiplatform-release.yml` publishes Windows zip + Linux tar.gz + Android APK + `SHA256SUMS.txt` and includes a fail-closed `fdroid` job that deploys the self-hosted F-Droid repository via GitHub Pages Actions (no `gh-pages` branch). The Linux artifact and F-Droid job are implemented and validated locally but have not yet been verified by a live tag/dispatch run; the self-hosted repository is not live until Pages is configured for GitHub Actions and the `FDROID_REPO_*` secrets are set. Official F-Droid is no longer blocked by proprietary audio (card 12), but still needs a source build recipe and owner approval.
- **No host migration, mid-match rejoin, or spectators:** v1 ends the match on host loss; Phase 10's risk gate shipped the restart-only rejoin fallback (mid-match rejoin/spectate disabled with a visible reason, dropped slot stays AI, host restarts a fresh match; `.context/RESYNC-DECISION.md`). No NAT punch-through or relay in v1; only LAN discovery, direct IP, manual port forwarding, and optional best-effort UPnP/NAT-PMP.
- **Local screens and HUD:** at most 4 local screens/players (`c_MaxScreenCount = 4`), even though 16 logical slots/teams exist. The 8bpp HUD can only show palette-safe nearest-fit markers; exact 24-bit colors are limited to 32bpp lobby/metadata/swatches, and full sprite recoloring is not in scope.
- **Android release and verification limits:** `assembleRelease`/`bundleRelease` fail closed without all four `CCCP_ANDROID_*` variables; debug builds do not, and on-device determinism needs a debuggable APK and an adb device/emulator. There is no unit-test framework; verification relies on compilation, `-headless -selftest`, determinism traces, independent review, and manual/touch smoke tests. `NetworkServer`, `NetworkClient`, `NetworkMessages.h`, `MultiplayerGame`, `MultiplayerServerLobby`, and legacy lobby/game GUI/Lua files are not compiled in either build system and are reference only; they are never revived or deleted without an approved plan.
