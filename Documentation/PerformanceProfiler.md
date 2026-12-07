# Performance profiler

The engine ships a hierarchical CPU profiler that aggregates every instrumented region into a
per-thread call tree. It is always available, has no external dependencies, and can write a
human-readable report plus a CSV export at the end of a run.

The profiler lives in `Source/System/Profiler.h` and `Source/System/Profiler.cpp`.

## Enabling it

| Argument | Effect |
| --- | --- |
| `-profile` | Records regions for the whole run. |
| `-profile-report <file>` | Records and writes the text report to `<file>` (also enables profiling). |
| `-profile-csv <file>` | Records and writes a CSV export to `<file>` (also enables profiling). |

The text report defaults to `ProfileReport.txt` when only `-profile` is given. When a report path is
set, two extra reports are written next to it:

- `<file>.scripts.txt` - per-script Lua time and call count, sorted by total time.
- `<file>.presets.txt` - per-class preset loading time, sorted by total time.

Profiling is off by default. When off, a `PROFILE_SCOPE` costs one relaxed atomic load and one
branch.

## Running a headless benchmark

`-headless` removes drawing and audio work and lets the simulation run without waiting on real time,
which makes it the fastest way to collect profiles. `-sim-updates` stops the run after a fixed number
of simulation updates, and `-seed` makes the run repeatable.

```powershell
& ".\build-msvc\Cortex Command.exe" -headless -seed 1000 `
    -activity GAScripted "Brain vs Brain" "Fredeleig Bunkers" `
    -sim-updates 20000 -profile -profile-report profile.txt -profile-csv profile.csv
```

`-determinism-record <file>` writes one checkpoint per simulation update and is useful to confirm
that a run actually simulated the requested number of updates:

```powershell
& ".\build-msvc\Cortex Command.exe" -headless -seed 1000 `
    -activity GAScripted "Tutorial Mission" "Tutorial Bunker" `
    -sim-updates 100 -determinism-record trace.txt
```

The last line of `trace.txt` should report update `100`.

## Reading the report

The header contains the number of registered regions, the number of recorded frames, the region
used as the percentage base, and frame time statistics (average, p50, p95, p99, maximum).

Two tables follow:

- **Flat profile, by self time** - every region sorted by exclusive time. `Self` excludes nested
  regions, so this is where a function's own cost shows up.
- **Inclusive time, all regions** - the same regions with inclusive time, minimum and maximum time
  per call.

Region names are prefixed with their full call path (`Game Loop > Simulation Update > ...`), so the
same function name used at different call sites stays distinguishable.

Times are wall-clock per thread and summed over all threads. Parallel sections (for example the
threaded AI or script updates) therefore overlap in real time and can add up to more than the frame
time. The percentage base is the widest root region, normally `Game Loop`, so percentages of
parallel work can exceed 100%. Treat parallel regions as "total CPU cost", not as latency.

## Instrumenting code

```cpp
#include "Profiler.h"

void SomeFunction() {
    PROFILE_SCOPE("Some Function");
    // ...
}
```

Rules:

- Pass a string literal or another pointer with static lifetime. The profiler stores the pointer,
  not a copy.
- Scopes are cheap but not free. A scope in code that runs millions of times per second (per pixel,
  per particle) adds measurable overhead. Instrument the entry points of subsystems first, then
  drill down while investigating.
- The macro expands to a uniquely named local object, so it must be used inside a function body and
  the name must be unique within the enclosing scope by construction.

## Tracy

Tracy instrumentation (`ZoneScoped`, `ZoneScopedN`, GPU zones) is already present throughout the
engine and is controlled by the `tracy_enable`, `tracy_callstack`, `tracy_on_demand` and
`tracy_debuginfod` meson options. Use Tracy when a timeline view is needed and the built-in profiler
when an aggregate report is enough.
