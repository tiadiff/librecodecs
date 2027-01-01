<p align="center"><img src="docs/logo.svg" width="112" alt=""></p>
<h1 align="center">HEVC, HEIC, &amp; More LibreCodec</h1>
<p align="center">Free, open source HEVC, HEIC and AV1 codecs for Windows 11 and 10.<br>Open more videos, photos and audio files in the apps you already use.</p>
<p align="center"><b><a href="#installation">Installation</a></b> &ensp;·&ensp;
  <b><a href="SHOWCASE.md">🖼️&nbsp;Showcase</a></b> &ensp;·&ensp;
  <b><a href="https://tiadiff.github.io/librecodec/">Website and guides</a></b>, also in
  <a href="https://tiadiff.github.io/librecodec/it/">Italiano</a>, <a href="https://tiadiff.github.io/librecodec/de/">Deutsch</a>, <a href="https://tiadiff.github.io/librecodec/es/">Español</a>,
  <a href="https://tiadiff.github.io/librecodec/fr/">Français</a> and <a href="https://tiadiff.github.io/librecodec/pt/">Português</a></p>
<p align="center">
  <a href="https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/actions/workflows/ci.yml"><img src="https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/actions/workflows/codeql.yml"><img src="https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/actions/workflows/codeql.yml/badge.svg" alt="Code analysis"></a>
  <a href="https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/releases/latest"><img src="https://img.shields.io/github/v/release/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT License"></a>
</p>

> [!NOTE]
> **New in 0.16.0:** Explorer shows the first page of documents even without Office, as well as circuit boards,
> 3D models and scanned books. Photos opens raw photos from cameras and phones. The Windows 11 media player plays
> AV2, MIDI and karaoke. [All changes](CHANGELOG.md) · [Automatic updates](#updates)

LibreCodec teaches Windows 10 and 11 to open HEVC and HEIC, AV1, MPEG-2, ProRes, DTS and many other
formats. It is not a player. It adds decoders to the places where Windows programs look for them, so that
the media player of Windows 11, Photos, Explorer, Firefox and other programs that rely on Windows simply work.

**Do you need HEVC?** An iPhone can send a photo as a JPEG, and an MP4 video can use H.264 instead of HEVC.
[Check the photo or video format in your browser](https://tiadiff.github.io/librecodec/check-file-format/).
The file stays on your device. If Windows cannot open it, see how to
[open HEIC photos](https://tiadiff.github.io/librecodec/heic-windows-11/) or
[play HEVC videos](https://tiadiff.github.io/librecodec/hevc-windows-11/).

**Picture but no sound?** Before installing anything, check the selected audio track.
[Troubleshoot AC-3 (Dolby Digital), E-AC-3 (Dolby Digital Plus) and DTS on Windows 11](https://tiadiff.github.io/librecodec/no-sound-dts-dolby/).

<img width="2572" height="1536" alt="LibreCodec 0.14.0 compared with 0.13.0 on 4K video in HEVC, H.264 Intra and ProRes 422 HQ: more frames per second and less processor time" src="https://github.com/user-attachments/assets/9de7e773-e761-4c56-928f-f0ab17db5559" />


| | Formats |
|---|---|
| **Video** | HEVC (H.265) and AV1, also with HDR10, HLG and Dolby Vision, their successors VVC (H.266) and AV2, H.264 with 10 bits, VP8, VP9, MPEG-1, MPEG-2, VC-1, AVS+, Theora, VP3 to VP7, Flash, RealVideo, Cinepak, Indeo, … |
| **Video production** | H.264, HEVC and MPEG-2 with 4:2:2 as cameras record them, ProRes, also RAW, DNxHD, DNxHR and DNxUncompressed, CineForm, DV and DVCPRO, FFV1, HuffYUV, Ut Video, MagicYUV, Lagarith, JPEG 2000, Hap, Dirac, APV, … |
| **Pictures** | HEIC, HEIF, AVIF, JPEG XL, JPEG 2000, raw photos of cameras and phones (`.dng` `.cr2` `.cr3` `.nef` `.arw` `.raf` `.rw2` `.orf` `.gpr` …), drawings (`.svg`, Adobe Illustrator `.ai`, those of Windows and Office `.wmf` `.emf`), Photoshop (`.psd` `.psb`), GIMP (`.xcf`), Krita (`.kra`), OpenRaster (`.ora`), medical devices (`.dcm`), textures of games (`.dds`), OpenEXR, Radiance HDR, Targa, QOI, PCX, Netpbm, DPX, SGI and Sun raster, FITS, Photo CD, PICT, IFF, XPM, …, with thumbnails in Explorer |
| **Previews in Explorer** | The first page of documents, without the program that has made them (`.pdf` `.docx` `.xlsx` `.pptx` `.doc` `.xls` `.ppt` `.rtf` `.odt` `.ods` `.odp` `.vsdx` `.xps` …), letters (`.eml` `.msg`), electronic invoices (`.xml`), what somebody has signed (`.p7m`), contacts and dates (`.vcf` `.ics`), notes of programmers (`.md` `.ipynb`), diagrams and maps of thoughts (`.drawio` `.excalidraw` `.bpmn` `.graphml` `.xmind` `.mm`), parts and machines from any program for construction (`.step` `.iges`), buildings (`.ifc`), circuits and boards (`.kicad_pcb` `.kicad_sch` `.brd` `.sch` and Gerber files), drawings (`.dxf`), models for 3D printers and for the screen (`.stl` `.3mf` `.obj` `.ply` `.glb` `.fbx` `.usdz` `.3ds` `.dae` `.wrl` `.vox` …), scans that look like photos (`.splat` `.spz` `.sog` …), points of laser scanners (`.las` `.pcd` `.xyz`), embroidery (`.pes` `.dst` `.jef` `.vp3` `.exp` `.hus` …), what 3D printers, mills, lasers and plotters make (`.gcode` `.bgcode` `.ctb` `.nc` `.plt` …), ways on a map (`.gpx` `.kml` `.fit`), maps (`.geojson` `.topojson` `.shp`), molecules (`.mol` `.sdf` `.pdb` `.cif`), what somebody has built in Minecraft (`.litematic` `.schem` `.schematic`) and in Blockbench (`.bbmodel`), figures for games (`.aseprite`), fonts for websites (`.woff2`), the icons of apps for phones (`.apk` `.ipa`), of programs from the Store (`.msix`), of extensions for browsers (`.crx`) and of mods for Minecraft (`.jar` `.mcpack`), things for games (`.unitypackage` `.uasset`), what children make with Scratch (`.sb3`), the covers of books (`.epub` `.mobi` `.azw3` `.fb2`) and comics (`.cbz` `.cbr` `.cb7`), scanned books (`.djvu`), and what is in the files of programs that you do not have: AutoCAD, SolidWorks, Inventor, CATIA, NX, Creo, Solid Edge, Fusion, Rhino, SketchUp, 3ds Max, Blender, FreeCAD, LightBurn, CorelDRAW, InDesign, `.eps`, Affinity, Sketch, Adobe XD, Procreate, Clip Studio Paint, documents of a Mac and of Publisher |
| **Audio** | Dolby Digital, Dolby Digital Plus, AC-4, TrueHD, DTS and DTS-HD, Opus and AAC with more channels than Windows supports, PCM in `.mkv` files, Vorbis, Monkey's Audio, WavPack, TTA, TAK, Musepack, DSD, dictation machines, … |
| **Music of notes** | MIDI files (`.mid` `.rmi`), with the instruments that every Windows has, and karaoke (`.kar`), with the words on the screen while they are sung. Music from trackers (`.mod` `.xm` `.s3m` `.it` …) and from game consoles (`.nsf` `.spc` `.vgm` `.gbs` …) |
| **Games and old computers** | Bink, Smacker, FLIC, RoQ, CRI, ATRAC, ADX and about a hundred others |
| **Subtitles** | In recordings from television: teletext and the pictures of DVB. Those of Blu-ray Discs and DVDs, the text in `.mp4` files and WebVTT. SRT and ASS in the files LibreCodec opens |
| **Files** | What Windows opens itself, like `.mp4`, `.mkv`, `.mpg` and `.m2ts`, also if a recording was never finished, and [more than 280 other kinds](src/setup/containers.cpp) like `.flv` `.ogv` `.mxf` `.rm` `.evo` `.trp` `.hevc` `.ivf` `.qt` `.dav` `.mlv` `.ogg` `.opus` `.ape` `.wv` `.dts` `.thd` |

- **Fast.** HEVC, AV1, VP9, MPEG-2, VC-1 and H.264 are decoded by the graphics card if it can, by the processor
  otherwise. HEVC can have 4:2:2 like the films of cameras, 4:4:4 or 12 bits. If the card of the player does not know the
  4:2:2 or the 12 bits of a large film, as is common with NVIDIA and AMD, the one inside an Intel processor does the
  work. If a computer is too slow for a film, it loses single pictures instead of standing still. This is
  [how fast it is](docs/performance.md).
- **Considerate.** What Windows does well stays with Windows. LibreCodec adds what is missing, and only takes a file
  over if Windows would fail with it or not see its subtitles. Where a format depends on an extension from the Store,
  LibreCodec steps in when that is gone. Removing LibreCodec leaves nothing behind.
- **Self-contained.** One library with [FFmpeg](https://ffmpeg.org),
  [dav1d](https://code.videolan.org/videolan/dav1d), [dav2d](https://code.videolan.org/videolan/dav2d),
  [libjxl](https://github.com/libjxl/libjxl), [LibRaw](https://www.libraw.org) and
  [some smaller ones](THIRD-PARTY-NOTICES.txt) inside, reduced to decoding. It only runs while a program uses it and has
  no code for the network: only `lcctl`, which looks for new versions, goes online.
- **Tested.** The test suite plays files in the important formats, also with the media engine that the media player of
  Windows 11 uses. It compares the pictures bit by bit with an independent decoder, the sound with the tones that went
  in, and tries hundreds of damaged files. LibreCodec has also been tried with 3912 films and sounds from the collection
  of FFmpeg, more than half of which users have sent to its developers, often because something was wrong with them:
  that engine plays 985 of them alone, and 3875 with LibreCodec. Of 466 HEIC and AVIF pictures from phones, cameras and
  the collections for testing such programs, only the seven that are broken on purpose stay closed. Of 1013 pictures in
  the other formats from such collections and from the web, 988 open, and 259 of 272 raw photos from about 190 cameras
  and phones.

## Installation

<img width="508" height="266" alt="The HEVC Video Extensions of Microsoft, sold in the Microsoft Store for 1.09 euros" src="https://github.com/user-attachments/assets/0fb4e28e-c525-4759-801f-3a0ce4774683" />

<br>Alternatively, the quickest way to achieve the same result for free is to use a single command in PowerShell:

```powershell
irm https://raw.githubusercontent.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/main/install.ps1 | iex
```

[install.ps1](install.ps1) downloads the latest release from GitHub, checks its SHA-256 checksum and installs it for all
users, as `install.cmd` does, so Windows asks for permission. Then restart the programs that should use the new formats.

Or by hand:

1. Download `HEVC-HEIC-and-More-LibreCodec-….zip` from the [latest release](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/releases/latest).
2. Extract it, and start `install.cmd` in the new folder.
3. Restart the programs that should use the new formats.

LibreCodec is [not signed yet](docs/code-signing.md), so Windows asks whether you really want to start it: choose
*Run*, or *More info* and then *Run anyway*. It does not ask if you tick *Unblock* in the properties of the archive
before you extract it. *Smart App Control*, where it is on, blocks unsigned programs without asking. The archives are
built by GitHub from the source code of their version, and GitHub
[certifies it](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/attestations). To check an archive you
have downloaded:

```powershell
gh attestation verify <archive> --repo tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS
```

Versions up to 0.14.0-alpha.1 were built before the repository got its current name: for them, write
`--repo tiadiff/librecodecs`. Newer releases also list the SHA-256 checksum of every file in `SHA256SUMS.txt`;
`Get-FileHash <archive>` in PowerShell computes it for the file you have. Microsoft Defender checks every version
before it is published. If a virus scanner objects all the same, [here](docs/code-signing.md#antivirus-programs) is
what you can do.

You need a 64-bit Windows 11, or Windows 10 from version 1809, on a processor from Intel or AMD. The tests run on
Windows 11 and on Windows Server 2022 and 2025; reports from Windows 10 are welcome.

To uninstall, look for **HEVC, HEIC, & More LibreCodec** under *Settings > Apps*.

### Updates

**LibreCodec keeps itself up to date.** Once a day Windows looks for a new stable version on GitHub, checks its SHA-256
checksum and installs it, without windows or questions. Test versions are left out, and nothing is downloaded over a
connection with a data limit. Programs that are running notice the new version after a restart. `lcctl status` shows
when the last check was.

In `C:\Program Files\LibreCodecs`, `lcctl update` installs a new version at once, and `lcctl update --automatic off`
ends the automatic updates; new versions respect that. [Architecture](docs/architecture.md#updates) explains how it
works, and what you have to trust.

Versions up to 0.14.0 and those named **LibreCodecs** do not do that yet. Install the new one over them once, in any of
the ways above. The folder stays the same.

### With a package manager

With [Scoop](https://scoop.sh):

```powershell
scoop bucket add librecodec https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS
scoop install librecodec/librecodec
```

Like `install.cmd`, Scoop installs LibreCodec for all users, so Windows asks for permission. It keeps itself up to date
like every installation, `scoop update librecodec` brings new versions as well, and `scoop uninstall librecodec` removes
it.

### Building it yourself

You need Git and [Visual Studio](https://visualstudio.microsoft.com) 2022 or later with *Desktop development with C++*.
In PowerShell, in a folder without spaces in its path:

```powershell
git clone https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS librecodecs
cd librecodecs
.\build.ps1
.\dist\lcctl.exe install --all-users
```

Without `--all-users` no administrator is needed. But then nothing works in programs that run as administrator, nor in
Store apps such as the media player of Windows 11, and files that Windows opens and fails with are not taken over.

### Good to know

**A double click** opens the files that only LibreCodec knows in the media player of Windows 11, if no other program is
responsible for them. Where there are several, Windows asks. *Open with > Choose another app* changes that later.

**Explorer** shows how long these files take, how large their pictures are, and the title, the artist, the album and the
cover of music. It also finds them when you search for *kind:music* or *kind:video*. For `.mkv` and `.webm` files it only
shows the length and the title: Windows does that itself, and accepts nobody else.

**Subtitles** are off until somebody chooses them. The media player of Windows 11 has a button for languages and
subtitles below the film. Those of teletext are called by their language and their page, like *Italian (777)*, and *CC*
stands for those that are made for the deaf.

**Web browsers** decode most films themselves, but not HEVC:

| | HEVC on web pages |
|---|---|
| Firefox | with LibreCodec, if the graphics card can decode it. It then also decodes AV1, instead of the processor |
| Chrome, Opera | always, if the graphics card can decode it. They do not ask Windows |
| Edge | only with the *HEVC Video Extensions* from the Store. It finds LibreCodec, but does not use anything else |

**Other users of the computer** can use the decoders in desktop programs at once, and everything else, such as Store apps
and HEIC pictures, after they have logged on again: Windows keeps that separately for every user.

**HEIC and AVIF pictures** are opened by the *HEIF Image Extensions* of Microsoft if those are installed, with the
decoders of LibreCodec instead of paid ones from the Store. They ignore transparency. If you need it, uninstall
them in *Settings > Apps*: then LibreCodec opens the pictures alone.

**Raw photos.** LibreCodec shows the photo that the camera put in the file. If it is small or missing, LibreCodec
can develop the sensor data in about a second. Colours can differ, especially with DNG files. The decoder tells
viewers when it has already turned the picture upright.

Photos and Explorer do not always use the same decoder. If Microsoft's *Raw Image Extension* is installed, it may
still handle the file. Some Canon CRW and Nikon NEF photos then open in Photos but have no thumbnail in Explorer.
A photo can also appear sideways in one version of Photos and upright in another.

**The files of other programs**, like drawings of AutoCAD or documents from a Mac, only have a thumbnail. It is a small
picture that the program has put into the file when it was saved. Whoever wants to see more needs the program.

**JPEG XL pictures** open in Photos. The app does not take the other new kinds, like `.psd`, `.ai`, `.xcf` or `.dcm`. If
no program is responsible for one of them, a double click opens it in *Windows Photo Viewer*, which has been in Windows
all the time. Other programs that use the imaging component of Windows can open them, too.

## The control tool

`lcctl.exe` comes with the download, and is in `C:\Program Files\LibreCodecs` after the installation:

```text
lcctl status [--all]             Show which formats this computer can decode, and who does it
lcctl install [--all-users]      Add the codecs to Windows
lcctl uninstall [--all-users]    Remove it
lcctl update [--check]           Install the latest version, or only show whether there is a newer one
lcctl probe <file> [--cpu]       Decode a file the way an application would, and time it
```

`lcctl probe <file> --details` also shows the work of the CPU on all threads and where Windows saw a video decode
engine at work in this process. This can be a different card from the one that receives the pictures. If the counters
are missing or the film is very short, there may be no reading. That does not mean the CPU did everything.
The counts of pictures in video and system memory describe the output only. Add `--cpu` for a comparison.

`--p010` asks for 10-bit video output instead of trying 8-bit NV12 first. If the reader refuses P010, the probe
fails rather than measuring a different format. This changes the request for this run only, not the file, other
players or the preferred decoder. It does not give an 8-bit film more detail.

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

- On Windows 10 with Web Media Extensions 1.0.20875.0, Opus 5.1 in Ogg (`.opus`, `.ogg`) can fail even though stereo
  plays. [Copying the sound to Matroska](docs/troubleshooting.md#opus-surround-in-ogg) (`.mka`) works without
  re-encoding it. Renaming the file does not.
- Videos that a player opens from the web are left to Windows, even if it fails with them. That concerns H.264 with 10
  bits or 4:2:2, AAC with more than six channels, and MPEG-2 with 4:2:2 if Microsoft's extension for MPEG-2 is installed.
- Teletext in Arabic and Hebrew is not shown. The subtitles of DVDs have numbers instead of names, and their colours are
  a guess, because both are in another file. In files LibreCodec opens, there are no subtitles at all before version
  2004 of Windows 10.
- Dolby Vision is shown as HDR10 or HLG. What it says about adapting every scene to a darker screen is not used. If the
  HEVC extension from the Store is installed, that one is asked first, and films in profile 5 look purple and green
  without the one for Dolby Vision.
- AV2 has only just come out. No graphics card decodes it yet, and its decoder for processors is still becoming faster.
  A film in Full HD with 10 bits and more than 30 pictures per second is too much for most computers.
- Pictures have 8 bits per colour in the end. OpenEXR, Radiance HDR and pictures with high dynamic range are adapted to
  an ordinary screen. OpenEXR files with several values per pixel and depth, or with colours in a lower resolution, do
  not open. Neither do Photoshop files in the mode *Multichannel*.
- Documents of Office are only drawn for their thumbnail. A line can end at another word than in Word, letters that go
  round in a bow are straight, and documents with a password or from before 1997 have none.
- What a thumbnail shows of a model, an embroidery or the instructions for a machine is only drawn for that, and nothing
  opens these files. Pictures on the surface of a model that are in files of their own are missing, and so is everything
  that a machine calculates itself, with variables in its instructions.
- Raw photos cannot be adjusted: they look the way the camera wanted them to, and nothing can be brought back that is
  too dark or too bright. Where it corrects its lens in a special way, the edges can be a bit different. The oldest two
  cameras of Sigma are not known.
- Drawings in `.svg` files are shown without filters, animations and scripts. Those of Adobe Illustrator have to be
  saved with the option *Create PDF Compatible File*, which is on by itself, and with version 9 or later. `.eps` files
  do not open, but many have a thumbnail.
- Of files with several pictures, such as the slices of a tomography or the pages of a drawing, only one is shown.
  Medical images are not shown exactly enough for a diagnosis. Files of GIMP lack the filters that version 3 can put on
  a layer.
- MIDI files are played with the instruments of Windows. Other sound banks, like `.sf2`, are not used, and neither are
  settings that only one maker of synthesizers knows.
- Protected content, like films from a Blu-ray Disc or a streaming service, cannot be decoded.
- LibreCodec reads. It cannot save or convert to any of these formats.

If something else fails, see [Troubleshooting](docs/troubleshooting.md).

## How it works

```mermaid
flowchart LR
    subgraph Programs
        A[Media players and other programs, also from the Store]
        B[Photos and other viewers]
        C[Explorer]
    end
    subgraph librecodecs.dll
        S[Media source]
        T[Decoder transforms]
        I[Image decoder]
        N[Thumbnails and properties]
    end
    A -- Media Foundation --> S & T
    B -- Windows Imaging Component --> I
    C -- shell extension --> N
    S & T & I & N --> F[FFmpeg, dav1d, dav2d, libjxl and others] --> G[GPU or CPU]
```

[Architecture](docs/architecture.md) explains the parts, and what we had to find out about Windows.

## Contributing

Reports about files that do not play are welcome, and so are changes: see [CONTRIBUTING.md](CONTRIBUTING.md).
Please report security problems [in private](SECURITY.md).

## Licence and patents

LibreCodec is under the [MIT License](LICENSE). It contains FFmpeg, Game Music Emu, mpg123 and LibRaw, which are under
the LGPL 2.1, and other software listed in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

Some formats, above all HEVC and VVC, are covered by patents in some countries. No patent licence comes with
LibreCodec, neither with the source code nor with the programs in the releases. Find out whether you need one before
you pass them on or build a product with them.

LibreCodec is not related to Microsoft or to the owners of the formats. Their names are used to say what the
software works with.
