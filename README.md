<p align="center"><img src="docs/logo.svg" width="112" alt=""></p>
<h1 align="center">LibreCodecs</h1>
<p align="center">The media formats Windows does not know, for the programs you already have.</p>
<p align="center">
  <a href="https://github.com/tiadiff/librecodecs/actions/workflows/ci.yml"><img src="https://github.com/tiadiff/librecodecs/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT License"></a>
  <a href="README.it.md">Italiano</a>
</p>

LibreCodecs teaches Windows 10 and 11 to open HEVC and HEIC, AV1, MPEG-2, ProRes, DTS and many other
formats. It is not a player. It adds decoders to the places where Windows programs look for them, so that
the media player of Windows 11, Photos, Explorer and other programs that rely on Windows simply work.

| | Formats |
|---|---|
| **Video** | HEVC (H.265), AV1, VVC (H.266), VP8, VP9, MPEG-1, MPEG-2, Theora, VP3 to VP7, Flash, RealVideo, Cinepak, Indeo, … |
| **Video production** | ProRes, DNxHD and DNxHR, CineForm, FFV1, HuffYUV, Ut Video, MagicYUV, Lagarith, JPEG 2000, DVCPRO, Hap, … |
| **Pictures** | HEIC, HEIF, AVIF, with thumbnails in Explorer |
| **Audio** | Dolby Digital, Dolby Digital Plus, TrueHD, DTS and DTS-HD, Opus and AAC with more channels than Windows supports, Vorbis, Monkey's Audio, WavPack, TTA, TAK, Musepack, DSD, … |
| **Files** | Everything Windows opens itself, like `.mp4`, `.mkv` and `.mpg`; for desktop programs also `.flv` `.f4v` `.ogv` `.mxf` `.rm` `.rmvb` `.vob` `.m2v` `.hevc` `.ivf` `.ogg` `.opus` `.ape` `.wv` `.dts` `.thd` … |

- **Fast.** HEVC, AV1, VP9, MPEG-2 and H.264 are decoded by the graphics card if it can, by the processor otherwise.
- **Considerate.** What Windows can decode stays with Windows. Removing LibreCodecs leaves nothing behind.
- **Self-contained.** One library with [FFmpeg](https://ffmpeg.org) and [dav1d](https://code.videolan.org/videolan/dav1d)
  inside, reduced to decoding. It only runs while a program uses it and has no code for the network.
- **Tested.** The test suite plays files in the important formats. It compares the pictures bit by bit with an
  independent decoder, the sound with the tones that went in, and also tries hundreds of damaged files.

## Installation

There is no ready-made download yet, so LibreCodecs has to be built first. You need Git and
[Visual Studio](https://visualstudio.microsoft.com) 2022 or later with *Desktop development with C++*. In
PowerShell, in a folder without spaces in its path:

```powershell
git clone https://github.com/tiadiff/librecodecs
cd librecodecs
.\build.ps1
.\dist\lcctl.exe install --all-users
```

Without `--all-users` no administrator is needed, but then nothing works in programs that run as
administrator.

Restart the programs that should use the new formats. To remove LibreCodecs, use *Settings > Apps* or
`lcctl uninstall`.

### Good to know

**Store apps**, among them the media player of Windows 11, only accept decoders in app packages. Windows
installs the package of LibreCodecs when its
[developer mode](https://learn.microsoft.com/windows/apps/get-started/enable-your-device-for-development) is
on, because the package is not signed. Without it everything else still works.

**HEIC and AVIF pictures** are opened by the *HEIF Image Extensions* of Microsoft if those are installed, with the
decoders of LibreCodecs instead of paid ones from the Store. They ignore transparency. If you need it, uninstall
them in *Settings > Apps*: then LibreCodecs opens the pictures alone.

**Other users of the computer** can use the decoders after an installation with `--all-users`. For Store apps and
pictures, everyone has to run `lcctl install` once: Windows keeps that separately for every user.

## The control tool

```text
lcctl status [--all]          Show which formats this computer can decode, and who does it
lcctl install                 Add LibreCodecs to Windows
lcctl uninstall               Remove it
lcctl probe <file> [--cpu]    Decode a file the way an application would, and time it
```

An example, with a video in 4K with 10 bits, 60 frames per second and 63 Mbit/s on an RTX 4070 and a Core
i7-11700K:

```text
> lcctl probe clip-4k60.mp4
Stream 0: video, HEVC (H.265), 3840x2160
  720 frames in 1.93 s: 372 frames per second, delivered in video memory
> lcctl probe clip-4k60.mp4 --cpu
  720 frames in 8.03 s: 90 frames per second, delivered in system memory
```

## What does not work

- Store apps take decoders from others, but nothing that opens files. So `.flv`, `.mxf`, `.ogv`, `.rm` and other files
  Windows cannot open itself do not play in the media player of Windows 11, only in desktop programs.
- H.264 belongs to the decoder of Windows, which refuses 10 bits and 4:2:2. LibreCodecs could decode that, but is not asked.
- Windows opens `.mkv` files itself and hides streams it has no name for, such as FFV1.
- The colours of Dolby Vision profile 5 are wrong, because its metadata is not used. Other profiles are shown as HDR10 or HLG.
- Protected content, like films from a Blu-ray Disc or a streaming service, cannot be decoded.
- LibreCodecs reads. It cannot save or convert to any of these formats.

If something else fails, see [Troubleshooting](docs/troubleshooting.md).

## How it works

```mermaid
flowchart LR
    subgraph Programs
        A[Desktop programs]
        B[Store apps]
        C[Photos and other viewers]
        D[Explorer]
    end
    subgraph librecodecs.dll
        S[Media source]
        T[Decoder transforms]
        I[Image decoder]
        N[Thumbnail provider]
    end
    A -- Media Foundation --> S & T
    B -- app service --> T
    C -- Windows Imaging Component --> I
    D -- shell extension --> N
    S & T & I & N --> F[FFmpeg, dav1d] --> G[GPU or CPU]
```

[Architecture](docs/architecture.md) explains the parts, and what we had to find out about Windows.

## Contributing

Reports about files that do not play are welcome, and so are changes: see [CONTRIBUTING.md](CONTRIBUTING.md).
Please report security problems [in private](SECURITY.md).

## Licence and patents

LibreCodecs is under the [MIT License](LICENSE). It contains FFmpeg, which is under the LGPL 2.1 or later,
and other software listed in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

Some formats, above all HEVC and VVC, are covered by patents in some countries. This repository only
contains source code. If you distribute programs built from it, find out whether you need a licence.

LibreCodecs is not related to Microsoft or to the owners of the formats. Their names are used to say what the
software works with.
