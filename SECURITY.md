# Security

LibreCodecs reads files from anywhere inside the processes of other programs. Problems that a file can cause are
therefore taken seriously: crashes, hangs, memory errors and leaks of data.

## Reporting

Please do not open a public issue. Use
[a private report](https://github.com/tiadiff/librecodecs/security/advisories/new) and include a file that shows the
problem if you can. You will get an answer within a week.

Problems in FFmpeg or dav1d are best reported to their developers
([FFmpeg](https://ffmpeg.org/security.html), [dav1d](https://code.videolan.org/videolan/dav1d)). Tell us as well if the
version used here is affected, so that we can update it.

## Supported versions

Only the latest version gets fixes.

## Good to know

- An installation for all users is in `C:\Program Files`, where only administrators can change it. One for a single user
  is in the profile of that user, so programs running as this user could replace it, as with every program there.
- The package for Store apps runs in a sandbox of its own and requests no capabilities.
- LibreCodecs does not look for updates. Watch the releases of the repository to learn about them.
