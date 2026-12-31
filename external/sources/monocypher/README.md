# Monocypher 4.0.2 (vendored)

Unmodified upstream copy of the Monocypher C cryptographic library, vendored for Phase 9
(tournament transport security). No local modifications.

## Provenance

- Upstream repository: https://github.com/LoupVaillant/Monocypher
- Pinned tag: `4.0.2` (`refs/tags/4.0.2`)
- Tag commit: `0d85f98c9d9b0227e42cf795cb527dff372b40a4` (verified via GitHub API;
  tag commit date 2023-09-02; release published 2023-09-03)
- Source archive (official release asset):
  https://github.com/LoupVaillant/Monocypher/releases/download/4.0.2/monocypher-4.0.2.tar.gz
  - Size: 939,996 bytes
  - SHA-256: `38d07179738c0c90677dba3ceb7a7b8496bcea758ba1a53e803fed30ae0879c`
  - Extracted `src/monocypher.c`, `src/monocypher.h`, and `LICENCE.md` byte-for-byte.
- Cross-checked against the GitHub tag archive:
  https://github.com/LoupVaillant/Monocypher/archive/refs/tags/4.0.2.tar.gz
  - Size: 358,285 bytes
  - SHA-256: `bc1ca30b1b2654e4e7daf2492c0d204200e55137f23fda6b7142fd7d523bd6b4`
  - Release code matches the tag archive except upstream `make dist` version stamping:
    raw tag files carry `// Monocypher version __git__` on line 1, while the release
    asset carries `// Monocypher version 4.0.2`.
- Raw tag reference URLs:
  - https://raw.githubusercontent.com/LoupVaillant/Monocypher/4.0.2/src/monocypher.c
  - https://raw.githubusercontent.com/LoupVaillant/Monocypher/4.0.2/src/monocypher.h
  - https://raw.githubusercontent.com/LoupVaillant/Monocypher/4.0.2/LICENCE.md
- Fetch date: 2027-01-01 (local; 2026-12-31 UTC).
- Version note: GitHub reports `4.0.3` (published 2026-06-15, EdDSA/Ed25519 timing-leak
  fix) as the newer latest release. This tree stays pinned to `4.0.2` as requested;
  optional Ed25519 is not vendored or used.

## Vendored files

| File | Bytes | Lines | SHA-256 |
| --- | ---: | ---: | --- |
| `external/sources/monocypher/monocypher.c` | 100,271 | 2,956 | `afe2b098c8569577a84488e0b98d276d1fba6506adea68bb9241a52111734c59` |
| `external/sources/monocypher/monocypher.h` | 12,175 | 321 | `f78bb31255cfb7beba66afd2137f5194c8a025cf40488b6cc1e295234d43f374` |
| `external/sources/monocypher/LICENCE.md` | 9,085 | 167 | `5f8360e4c06ddcc584bdb4b210c6af824c4bb301e6a9a521869b6d90795ca4b3` |
| `Licences/monocypher.txt` | 9,085 | 167 | `5f8360e4c06ddcc584bdb4b210c6af824c4bb301e6a9a521869b6d90795ca4b3` |

`Licences/monocypher.txt` is a byte-identical copy of `LICENCE.md`. All files use LF
line endings and end with a newline. Both `monocypher.c` and `monocypher.h` start with
`// Monocypher version 4.0.2`; the header exposes 43 `crypto_*` functions and carries
`SPDX-License-Identifier: BSD-2-Clause OR CC0-1.0`. The optional Ed25519 sources under
`src/optional/`, upstream tests, and docs are not vendored.

## License

Dual-licensed at the recipient's option: **BSD-2-Clause OR CC0-1.0**
(`SPDX-License-Identifier: BSD-2-Clause OR CC0-1.0`). Upstream copyrights are by Loup
Vaillant, Michael Savage, and Fabio Scotoni. The complete upstream licence text is
preserved in `external/sources/monocypher/LICENCE.md` and `Licences/monocypher.txt`.

## Integration notes

- Compile `monocypher.c` in exactly one translation unit; other translation units include
  `monocypher.h`. The header wraps declarations in `extern "C"` for C++ unless
  `MONOCYPHER_CPP_NAMESPACE` is defined.
- Header dependencies are `<stddef.h>` and `<stdint.h>` only; the implementation includes
  `monocypher.h`. No platform APIs or external dependencies.
- Optional Ed25519 (`monocypher-ed25519.c/.h`) is not included; Monocypher also does not
  provide SHA-256, so the separate vendored `external/sources/sha256/` remains in use for
  manifest hashing.
