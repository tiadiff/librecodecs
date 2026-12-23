# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com), the versions
[Semantic Versioning](https://semver.org).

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

[0.1.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.1.0
