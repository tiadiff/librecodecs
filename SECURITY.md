# Security

LibreCodec reads files from anywhere inside the processes of other programs. Problems that a file can cause are
therefore taken seriously: crashes, hangs, memory errors and leaks of data.

## Reporting

Please do not open a public issue. Use
[a private report](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/security/advisories/new) and include
a file that shows the problem if you can. You will get an answer within a week.

Problems in FFmpeg, dav1d or dav2d are best reported to their developers
([FFmpeg](https://ffmpeg.org/security.html), [dav1d](https://code.videolan.org/videolan/dav1d),
[dav2d](https://code.videolan.org/videolan/dav2d)). Tell us as well if the version used here is affected, so that we can
update it.

## Supported versions

Only the latest version gets fixes.

## Good to know

- An installation for all users is in `C:\Program Files`, where only administrators can change it. One for a single user
  is in the profile of that user, so programs running as this user could replace it, as with every program there.
- In Store apps LibreCodec runs in the sandbox of the app and can do no more than the app itself.
- LibreCodec reads the beginning of every MP4, QuickTime, Matroska, MPEG, AAC and FLAC file that a program opens with
  Media Foundation, to find out whether Windows can play it. Files from the web are the exception.
- An installation for all users [updates itself](docs/architecture.md#updates) once a day from the releases of this
  repository. That is the only connection LibreCodec makes, the library in other programs makes none, and
  `lcctl update --automatic off` ends it. One for a single user is only updated with `lcctl update`.
