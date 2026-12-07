# Engine performance improvement plan

Status: work in progress on branch `perf/engine-optimization`.

This document records the measured baseline, the optimizations already applied, and the
prioritized backlog for further work. All numbers come from the built-in profiler described in
[PerformanceProfiler.md](PerformanceProfiler.md).

## 1. Measurement method

- Build: MSVC x64 release (`meson --buildtype=release`, LTO disabled).
- Benchmark: headless run of `GAScripted` "Brain vs Brain" on "Fredeleig Bunkers", fixed seed,
  20,000 simulation updates, three repetitions, median reported.
- Startup is measured separately with a short run, since module loading is a fixed cost.
- Metric: self time per profiled region. Parallel regions are summed over threads, so they
  represent CPU cost rather than latency.
- Frame statistics (p50/p95/p99) come from the main loop's per-iteration timings.

Run-to-run variance on this machine is roughly 5-10% for the total, mostly from the parallel AI and
script sections and OS scheduling. Conclusions are only drawn from differences larger than that.

## 2. Baseline hot spots

Median of three 20k-update runs, in milliseconds:

| Region | Time | Share |
| --- | ---: | ---: |
| Lua script execution (`Lua pcall`) | 4,178 | ~28% |
| Threaded AI script work (sum over worker threads) | 1,828 | ~12% |
| Actor update subtree (`Actor Update` / `MOSRotating Update`) | ~1,600 | ~11% |
| Physics travel (`AtomGroup Travel`, actors and items) | ~1,290 | ~9% |
| `PreControllerUpdate` | 1,018 | ~7% |
| Multithreaded script dispatch (`Multithreaded Scripts Update`) | ~1,000 | ~7% |
| Particle travel (`MOPixel Travel`) | 708 | ~5% |
| Startup module loading (`DataModule Create`) | 1,496 | fixed cost |
| Startup manager init (`FrameMan`, `MenuMan`, `WindowMan`, `LuaMan`) | ~890 | fixed cost |
| Ray casting after the optimization below (`CastMaxStrengthRayMaterial`) | 158 | ~1% |

Startup totals about 2.5 s before the game loop begins, of which about 1.5-1.8 s is data module
loading and about 0.9 s is manager initialization.

The per-script breakdown for the same workload shows where the Lua time goes:

| Script | Time | Calls |
| --- | ---: | ---: |
| `Data/Base.rte/AI/HumanAI.lua` | 1,566 ms | 52,262 |
| `BrainvsBrain` activity script | 154 ms | 10,001 |
| `Browncoats.rte/.../Heatlance.lua` | 140 ms | 10,893 |
| `Imperatus.rte/Actors/Shared/Robot.lua` | 128 ms | 29,994 |
| `Techion.rte/.../MicroPulsar.lua` | 51 ms | 15,820 |

HumanAI alone is more than a third of all Lua time, at about 30 microseconds per call.

## 3. Completed optimizations

### 3.1 Profiler subsystem

Added `Source/System/Profiler.{h,cpp}`: a hierarchical, multithread-aware CPU profiler with
per-region call counts, inclusive/exclusive/min/max time, frame time percentiles, a text report and
a CSV export. Instrumented the main loop, managers, movable object update/travel, atom group physics,
ray casting, script dispatch and startup phases. Added a per-script timing accumulator to `LuaMan`
that is written next to the main report.

### 3.2 Ray casting fast path

`SceneMan::CastMaxStrengthRayMaterial` previously called `GetTerrMatter` for every sampled pixel,
which repeats a scene assert, a wrapping call chain, a debug check and bounds checks, and it
re-derived each material's integrity through the material palette. The loop now hoists the terrain
bitmap, its dimensions, wrap flags and debug flag, reads pixels directly, and looks integrity up in
a cached per-material table.

Result with a comparable number of rays (~830k): **~637 ms -> ~158 ms, about 4x faster**. The same
fast path was applied to `CastStrengthRay`, and `GetTerrMatter` itself was inlined and simplified,
which also benefits `Atom::Travel` and every other pixel query.

### 3.3 Headless audio skip

`AudioMan::Update` now returns immediately in headless mode. A headless run has no audio device and
nothing to position or mix, so FMOD was doing ~60 ms of pointless work per 1,000 updates (FMOD
system update plus 3D channel positioning).

### 3.4 Atom travel terrain access

`Atom::Travel` and `AtomGroup::PushTravel` repeated `SceneMan::WrapPosition` and
`SceneMan::GetTerrMatter` for every stepped pixel and every Atom. Both loops now hoist the material
bitmap, its dimensions, wrap flags and debug flag, and read terrain through a local inline helper.
`GetTerrMatter` itself was simplified in the same way. This removes the per-pixel assert, call chain
and bitmap lookup from the physics inner loops.

### 3.5 Script dispatch

- `RunScriptedFunctionInAppropriateScripts` returns immediately when an object has no scripted
  functions, before hashing the function name.
- The unique ID string is cached on the object instead of being rebuilt with `std::to_string` for
  every script call.
- The self object is pushed with a single table lookup. The old path looked the entry up twice
  (once to test it, once to push it) and took the recursive mutex twice per call.
- Script timing clocks and the timing map are only updated when the on-screen stats or the
  profiler are active, and the sorted-timings view is only rebuilt when it is shown.
- Per-object script measurements in the movable update loops are skipped when stats are hidden.

### 3.6 Rendering

- The background shader was cloned from its preset every frame. It is now cached on `FrameMan`.
- `Shader::GetUniformLocation` and all name-based uniform setters cache `glGetUniformLocation`
  results, removing a driver round-trip per uniform set.

### 3.7 Per-class preset load profile

`PresetMan` now accumulates loading time per entity class and writes it next to the main report as
`<report>.presets.txt`. The first breakdown shows the cost is spread out rather than concentrated in
one class:

| Class | Time | Count |
| --- | ---: | ---: |
| Scene | 339 ms | 121 |
| TerrainObject | 133 ms | 427 |
| MOSRotating | 115 ms | 1,655 |
| HDFirearm | 93 ms | 125 |
| BunkerAssembly | 84 ms | 192 |
| MOSParticle | 83 ms | 2,097 |
| Attachable | 58 ms | 136 |
| AEmitter | 55 ms | 1,303 |
| AHuman | 50 ms | 34 |
| Icon | 39 ms | 93 |

This supports the conclusion that startup needs an architectural change (lazy or parallel preset
loading) rather than a micro-optimization of one class.

## 4. Backlog

Priorities are based on measured share, expected gain, and risk. P0 items are the next ones to
attack, P3 is opportunistic.

### P0 - Lua and AI execution (largest single cost)

- `HumanAI.lua` is a thin wrapper: it forwards to `NativeHumanAI.lua`, a 640-line Lua AI. The 30
  microseconds per call are therefore Lua work, not a C++ bottleneck.
- Profile `NativeHumanAI:Update` per section (behavior selection, target search, path handling,
  movement) and move its hottest inner loops into C++ bindings, or cache decisions that are
  recomputed every update.
- Check whether both `ThreadedUpdateAI` and `UpdateAI` run for the same actor in the same update.
  If they do, evaluate whether one of them is redundant for a given AI mode.
- Reduce the number of script entry points per movable object. Each call currently goes through
  `RunScriptedFunctionInAppropriateScripts`, a string-keyed map lookup, a recursive mutex, a global
  table lookup by string ID and a Lua call.
- Consider batching calls per Lua state: one Lua dispatcher call for all objects of a state instead
  of one C++ -> Lua transition per object.
- Audit LuaJIT settings (JIT enabled, GC step size, string interning) for the AI states.

### P0 - Startup loading (~1.5-1.8 s)

- The per-class profile (section 3.7) shows the cost is spread over Scene, TerrainObject,
  MOSRotating, HDFirearm, BunkerAssembly and hundreds of smaller classes. Micro-optimizing a single
  class will not move the needle.
- Evaluate parallel module loading. Modules are mostly independent until preset cross-references
  are resolved; a two-phase load (parse in parallel, resolve serially) fits the existing
  architecture.
- Evaluate lazy preset instantiation: load the index, instantiate a preset the first time it is
  requested. This trades memory and complexity for startup time.
- Reader/ContentFile fast path: buffer file reads, avoid repeated `std::string` construction in the
  property parser.
- `System::PathExistsCaseSensitive` keeps the directory tree in a `std::vector<size_t>` and does a
  linear search per lookup. It is cheap today (~10k calls, a few ms), but it should be an
  `unordered_set` before any module count grows.

### P1 - Physics

- `AtomGroup::Travel` and `Atom::Travel` remain the core physics cost. After the `GetTerrMatter`
  cleanup, the next step is to hoist terrain access in the atom segment loop the same way it was
  done for rays, and to batch MOID queries through the spatial partition grid.
- Profile collision resolution separately from integration to see whether broadphase, narrowphase
  or response dominates.
- Replace `std::deque` with `std::vector` for `m_Actors`, `m_Items` and `m_Particles` where pointer
  stability is not required. Iteration over deques has poor cache locality.
- Consider a structure-of-arrays layout for particles (position, velocity, mass, lifetime), which
  are the most numerous objects and are updated in tight loops.
- Remove per-entity `PerformanceMan` clock reads from release builds or gate them behind the
  on-screen stats flag.

### P1 - Rendering (needs a GPU-side capture)

Rendering is skipped in headless mode, so it is not covered by the numbers above. Use Tracy GPU
zones on a windowed run before changing anything.

- `FrameMan::Draw` clones the "Background" shader preset from `PresetMan` every frame. Cache the
  shader instead of cloning it per frame.
- Profile scene layer blits, primitive batching and post-processing passes.
- Check for software fallbacks in the Allegro-compatible drawing path.

### P2 - Actor update

- The `MOSRotating::Update` recursion (attachables and wounds are full movable objects) is a large
  share of the actor subtree. Profile per attachable type and look for repeated work.
- `AHuman::PreControllerUpdate` measured 5.7 microseconds per call (about 1.1 s per 20k updates).
  Most of it is limb push-travel and walk-angle work. Add scopes around `PushAsLimb`,
  `FlailAsLimb`, `UpdateWalkAngle` and `UpdateLimbPathSpeed` and optimize the largest one.
- `ACrab::PreControllerUpdate` has the same structure and should be measured the same way.

### P2 - Script dispatch overhead

- Use `std::string_view` keys with a transparent hash for `m_FunctionsAndScripts`, or an interned
  function ID, to avoid string construction at call sites.
- Avoid the recursive mutex in single-threaded phases (the main state is only ever touched by one
  thread at a time).
- Skip disabled scripts before locking the state.

### P3 - Toolchain

- Enable LTO for release builds and measure. Check `b_lto` and `b_ndebug` interactions first.
- Consider PGO: run the benchmark activity to collect a profile, then rebuild.
- Check whether `/arch:AVX2` is viable for the physics and raster code. The build currently pins
  SSE2 for determinism, so this needs a determinism review.
- Unity builds or precompiled headers are already partially in place; verify the PCH covers the
  hottest translation units.

## 5. Targets

- Short term: 15-20% reduction in median simulation update time from the physics and script
  dispatch items, with no behavior change.
- Medium term: halve Lua AI time through batching and C++ hot paths.
- Startup: bring module loading under 1 s.

## 6. Risks

- **Determinism.** The simulation is expected to be bit-identical across platforms. Any change to
  floating point evaluation order, RNG consumption or iteration order must be validated with
  `-determinism-record` / `-determinism-verify` and `Tools/determinism_test.py`.
- **Parallel accounting.** Summed thread time exaggerates parallel sections. Compare medians of
  several runs and use wall-clock frame percentiles for latency conclusions.
- **Profiler overhead.** Deep instrumentation in per-object code changes absolute timings. Use it
  for attribution, then remove the deepest scopes before quoting final numbers.
- **Data-dependent workloads.** Different activities spawn different object counts. Always compare
  the same activity, seed and update count.
