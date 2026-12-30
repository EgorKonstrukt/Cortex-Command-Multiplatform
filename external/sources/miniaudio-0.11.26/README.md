# miniaudio 0.11.26 (vendored)

Unmodified upstream copy of the miniaudio single-header audio library, vendored for card 12
(FMOD replacement). No local modifications.

## Provenance

- Upstream repository: https://github.com/mackron/miniaudio
- Pinned commit: `877ea4a7c2601c7b0f2a44e83dfac42e6470fea6` (master, 2026-10-31, "Version 0.11.26")
- Source file: `miniaudio.h`
  - Raw URL: https://raw.githubusercontent.com/mackron/miniaudio/877ea4a7c2601c7b0f2a44e83dfac42e6470fea6/miniaudio.h
  - Size: 4,161,918 bytes (96,949 lines)
  - SHA-256: `6b376c7fbb1352ba1e0e432ab66069b335ea9405e45cb6c30b97ef0f3c9c3e0e`
  - Version macros in header: `MA_VERSION_MAJOR 0`, `MA_VERSION_MINOR 11`, `MA_VERSION_REVISION 26`
  - Header banner: `miniaudio - v0.11.26 - 2026-10-31`
  - Modifications: none (byte-identical to the upstream file at the pinned commit)

## License

Dual-licensed at the user's choice: **Public Domain (Unlicense)** or **MIT No Attribution (MIT-0)**.

- Upstream license: https://raw.githubusercontent.com/mackron/miniaudio/877ea4a7c2601c7b0f2a44e83dfac42e6470fea6/LICENSE
- Local copy: `Licences/miniaudio.txt`
  - Size: 2,597 bytes
  - SHA-256: `457f1b500e0adf6bc059edddfa78a2f62012e7c3bb43476c20e0bd23b25ba0eb`
- The complete dual-license statement is also embedded at the end of `miniaudio.h`.

## Integration notes

- Compile the implementation in exactly one translation unit:
  ```c
  #define MINIAUDIO_IMPLEMENTATION
  #include "miniaudio.h"
  ```
  `MA_IMPLEMENTATION` is accepted as an alias for `MINIAUDIO_IMPLEMENTATION`.
- Include `miniaudio.h` without either macro in every other translation unit.
- Optional Ogg Vorbis decoding: miniaudio 0.11.26 can use the vendored `stb_vorbis.c` as its
  built-in Vorbis backend. In the miniaudio implementation translation unit, include the
  stb_vorbis header before `miniaudio.h`:
  ```c
  #define STB_VORBIS_HEADER_ONLY
  #include "stb_vorbis.c"
  #define MINIAUDIO_IMPLEMENTATION
  #include "miniaudio.h"
  ```
  This defines `STB_VORBIS_INCLUDE_STB_VORBIS_H`, causing miniaudio to define `MA_HAS_VORBIS` and
  compile its `ma_stbvorbis` decoder and Vorbis auto-probe path. Link the stb_vorbis
  implementation from a separate translation unit (`#include "stb_vorbis.c"` without
  `STB_VORBIS_HEADER_ONLY`).
- Without the stb_vorbis header present, miniaudio only provides built-in WAV, FLAC and MP3
  decoders (disable unused ones with `MA_NO_WAV`, `MA_NO_FLAC`, `MA_NO_MP3`; other size options
  are documented in section 2.7 "Build Options" in `miniaudio.h`).
