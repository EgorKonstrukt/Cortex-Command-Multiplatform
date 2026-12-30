# Fastlane Android metadata

This directory supplies localized store metadata for the self-hosted F-Droid
repository and is compatible with the official F-Droid/fastlane layout (the
proprietary audio blocker was removed by card 12).

`en-US/` contains:

- `title.txt` - app name (required)
- `short_description.txt` - summary, <= 80 characters (required)
- `full_description.txt` - full description, <= 4000 characters (required)
- `changelogs/default.txt` - fallback "What's new" text (<= 500 characters);
  per-version files can be added as `changelogs/<versionCode>.txt`
- `images/` - graphics directory; the workflow copies image files into the
  generated F-Droid metadata and ignores placeholder files

## Images

The required graphics are present in `en-US/images/`:

- `icon.png` - 512x512 PNG icon, generated from `Resources/ccicon1024.png`.
- `featureGraphic.png` - 1024x500 PNG feature graphic.
- `phoneScreenshots/1.png` .. `4.png` - 1280x720 landscape gameplay captures
  from repository `ScreenShots/` (`ScreenDump 2026-12-08` x3 and
  `ScreenDump 2026-12-29 17-52-33` x1); these are desktop captures used until
  on-device Android screenshots are available.

Optional follow-ups:

- Replace or supplement `phoneScreenshots/` with verified Android gameplay
  screenshots (PNG/JPEG/WebP, landscape, numbered `1.png`, `2.png`, ...) during
  a future release if desired.
- Add `images/promoGraphic.png` if available.

F-Droid metadata also accepts `ru-RU/` with the same text file layout; it is
optional and not included yet.
