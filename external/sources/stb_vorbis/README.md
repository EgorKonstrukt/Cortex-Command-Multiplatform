# stb_vorbis 1.25 (vendored)

Unmodified upstream copy of the stb_vorbis single-file Ogg Vorbis decoder, vendored for card 12
(FMOD replacement). No local modifications.

## Provenance

- Upstream repository: https://github.com/nothings/stb
- Pinned commit: `21866938dc8288aec83f31bb02e655a0d3847cd7` (master, 2026-12-11)
- Source file: `stb_vorbis.c`
  - Raw URL: https://raw.githubusercontent.com/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7/stb_vorbis.c
  - Size: 199,371 bytes (5,720 lines)
  - SHA-256: `97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764`
  - Header banner: `Ogg Vorbis audio decoder - v1.25 - public domain`
  - Modifications: none (byte-identical to the upstream file at the pinned commit)

## License

Dual-licensed at the user's choice: **MIT** or **Public Domain (Unlicense)**.

- Upstream license: https://raw.githubusercontent.com/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7/LICENSE
- Local copy: `Licences/stb_vorbis.txt`
  - Size: 2,588 bytes
  - SHA-256: `eb36e45c704dd0b59730115523e089b051852625b4db0a6fe76c991900af20e7`
- The complete MIT / Public Domain license statement is also embedded at the end of `stb_vorbis.c`.

## Integration notes

- `stb_vorbis.c` is a single-file C library containing both the public declarations (the header
  section, guarded by `STB_VORBIS_INCLUDE_STB_VORBIS_H`) and the implementation (guarded by
  `#ifndef STB_VORBIS_HEADER_ONLY`). Version 1.25 has **no** `STB_VORBIS_IMPLEMENTATION` macro.
- Implementation translation unit: `#include "stb_vorbis.c"` (without `STB_VORBIS_HEADER_ONLY`).
  This compiles both declarations and the implementation.
- Header-only translation unit: define `STB_VORBIS_HEADER_ONLY` before including `stb_vorbis.c`:
  ```c
  #define STB_VORBIS_HEADER_ONLY
  #include "stb_vorbis.c"
  ```
- The public functions have external linkage and are wrapped in `extern "C"` when compiled as C++
  (the library also builds as C++).
- Optional compile-time reductions: `STB_VORBIS_NO_PUSHDATA_API`, `STB_VORBIS_NO_PULLDATA_API`,
  `STB_VORBIS_NO_STDIO`, `STB_VORBIS_NO_INTEGER_CONVERSION`, `STB_VORBIS_NO_COMMENTS`,
  `STB_VORBIS_NO_HUFFMAN_BINARY_SEARCH`, `STB_VORBIS_NO_INLINE_DECODE`,
  `STB_VORBIS_NO_DEFER_FLOOR`. Do not disable the pushdata API, pull-data API or stdio when used
  with miniaudio 0.11.26: its built-in stb_vorbis backend calls `stb_vorbis_open_pushdata`,
  `stb_vorbis_decode_frame_pushdata`, `stb_vorbis_flush_pushdata`, `stb_vorbis_open_filename`,
  `stb_vorbis_open_memory`, `stb_vorbis_get_info`, `stb_vorbis_get_samples_float_interleaved`,
  `stb_vorbis_seek`, `stb_vorbis_stream_length_in_samples` and `stb_vorbis_close`.
