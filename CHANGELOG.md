# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com), the versions
[Semantic Versioning](https://semver.org).

## [0.2.0] - 2026-12-24

### Added

- Files that Windows opens and then cannot play: `.mp4`, `.mov` and `.mkv` with H.264 with 10 bits, 4:2:2 or 4:4:4, AAC
  with more than six channels, or MPEG-2 with 4:2:2; `.mp4` with MP2 or PCM; `.mkv` with ProRes, DNxHD, FFV1, True Audio,
  WavPack and others. All other files stay with Windows.
- PCM with more than one channel in `.mkv` files.
- Store apps, like the media player of Windows 11, also play the files Windows cannot open itself, such as `.flv`, `.mxf`,
  `.rm` and `.ape`.
- Uncompressed video with 10 bits (v210) in `.avi` files.

### Changed

- Store apps work without the developer mode of Windows. They need an installation for all users now, and every other
  user of the computer has to run `lcctl install` once.
- Opus is decoded by LibreCodecs, also where Windows has a decoder. That only knows mono and stereo, and many players
  showed nothing of films with surround sound in Opus.

### Fixed

- Jumping to another place could end the playback with an error, in files LibreCodecs opens itself and programs that use
  the media engine of Windows, like its media player.
- Apple Lossless in `.m4a` files did not play any more in such programs.
- Sorenson Spark in `.flv` files did not play there either.
- `.avi` files with several palettes stopped with an error.
- The sampling rate of surround sound in `.flv` files was wrong.

## [0.1.0] - 2026-12-24

The first version.

### Added

- Decoders for 73 video and 78 audio formats as Media Foundation transforms, on the graphics card for HEVC, AV1, VP9,
  MPEG-2 and H.264.
- A media source for files Windows cannot open, such as `.flv`, `.mxf`, `.ogv` and `.rm`.
- HEIC and AVIF pictures for programs that use the Windows Imaging Component.
- Thumbnails in Explorer for these files and pictures.
- A package that offers the decoders to Store apps.
- `lcctl` to install and remove all of this, and to find out who decodes what.

[0.2.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.2.0
[0.1.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.1.0
