# sha-2 (vendored SHA-256)

Vendored C99 SHA-256 implementation used by Phase 8 (mod/script manifest + verified mod sync).
Public domain / 0BSD (Unlicense or Zero Clause BSD at your option). No local modifications.

## Provenance

- Upstream repository: https://github.com/amosnier/sha-2
- Pinned commit: `565f65009bdd98267361b17d50cddd7c9beb3e6c` (master, fetched 2027-01-01)
- Source files (byte size and upstream SHA-256 reference):
  - `sha-256.c` - 7,516 bytes - SHA-256 `7a74437adc78576b8faff060f9573ba88a6da798914f45d263c75b149add3d27`
  - `sha-256.h` - 4,312 bytes - SHA-256 `c2173d83813a0c29fcc3345ce489766efeadee6a52ca927ecd0f917a120df9fb`
  - `LICENSE.md` - 2,202 bytes - SHA-256 `506de94a03e23bbc34e32a8b628b56688ac7c33672982388822816887727f1ac`
  - `README.md` (upstream) - 3,886 bytes - SHA-256 `3691c80fbc973ff2417341e13f0540e2b08f6c07a81a800ca8852fb5d15bf2ce`
- Local copies were transcribed from the pinned commit's raw files. The implementation is only
  used through the `RTE::Sha256` wrapper; correctness is verified against FIPS 180-4 / NIST
  vectors in `-headless -netselftest` (empty string, "abc", two-block message, 1,000,000 'a',
  boundary lengths 55/56/57/64).
- Upstream design: C99, portable endianness-independent, no dependencies beyond `<stdint.h>` /
  `<string.h>`, explicitly C++-compatible (see `sha-256.c` cast note). Upstream reports testing
  with NIST SHA-256 examples on x86-64 and a 16-bit DSP.

## License

Unlicense or Zero Clause BSD (0BSD), at your option. Local license copy:
`Licences/sha-256.txt` and `external/sources/sha256/LICENSE.md`.

## Integration notes

- Single implementation translation unit: `Source/System/sha256_impl.cpp` includes the vendored
  `sha-256.c` directly (C++ compilation; the header wraps declarations in `extern "C"`).
- Public RTE wrapper: `Source/System/Sha256.h` / `Source/System/Sha256.cpp` (`RTE::Sha256`).
- The file is compiled on Windows (MSVC `RTEA.vcxproj`), Linux/macOS/Android (Meson), with no
  platform crypto APIs and no additional dependencies.
- No cryptocurrency/secret-key use: SHA-256 here is a content digest for manifests and sync
  verification only (DR-SEC-1 forbids custom crypto; Phase 9 Monocypher is separate).
