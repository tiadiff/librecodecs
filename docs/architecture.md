# Architecture

LibreCodecs is one library, `librecodecs.dll`, with a small tool, `lcctl.exe`, that registers it. Windows loads
the library into whatever program needs a decoder. That decides most of the design: the code runs in processes
that belong to others, next to other code, on files from anywhere.

## The parts

| Folder | Task |
|---|---|
| `src/codecs` | The table of formats, and decoding with FFmpeg: packets in, frames out |
| `src/transforms` | The decoders as Media Foundation transforms (MFTs), and the delivery of frames in memory or as textures |
| `src/source` | The media source, for files Windows cannot open |
| `src/image` | HEIC and AVIF for the Windows Imaging Component (WIC), thumbnails for Explorer |
| `src/setup` | Which formats are missing on this computer, and the registry |
| `src/dll` | The entry points of the library, and the service for Store apps |
| `src/common` | FFmpeg glue, reading from the streams of Windows, tracing |
| `tools/lcctl` | The control tool with the installation |
| `ports`, `triplets` | How vcpkg builds FFmpeg: only the decoders we need, statically linked |

### From a file to the screen

1. A program opens a file. Media Foundation looks for a *byte stream handler* by the extension or the content
   type. For `.mp4` and `.mkv` that is one of Windows; for `.flv` it is ours.
2. The handler creates a *media source* that delivers compressed samples and describes them with a media type.
3. For every stream the pipeline looks for a transform that takes this type. Ours is asked when Windows has no
   decoder, or when its decoder refuses the stream.
4. `PacketReader` turns samples into packets with exactly one frame each. `VideoDecoder` feeds them to FFmpeg, on
   the graphics card if there is a Direct3D 11 device and the driver supports the stream. If the driver gives up,
   the packets since the last key frame are decoded again on the processor.
5. `FrameWriter` copies the frame to a sample in the format the pipeline has chosen. Frames from the graphics card
   stay there.

A decoder works as soon as it gets a sample, and accepts the next one exactly when nothing is waiting any more. That
keeps the rules of MFTs simple: a caller is never told to wait and to go on at the same time.

### The table of formats

[`codec_table.cpp`](../src/codecs/codec_table.cpp) is the only place that knows which identifiers a format has. The
decoders, the registration, the package for Store apps and `lcctl` are all driven by it.

Most formats have many identifiers, because every kind of file brings its own, and Windows may know only some of them.
So `lcctl` looks at each one and registers our decoders for those that nobody else decodes.

Every format also has a private identifier, which only our own media source uses. With it, a stream is certain to get
our decoder. The source gives official names only to what others are known to decode well.

## What we had to find out about Windows

Some of this is not documented, and some of it contradicts what can be read elsewhere. It was observed on
Windows 11 with build 26300.

**A registered decoder is not a working one.** Windows 11 Home lists an MPEG-2 decoder that refuses to be created
because there is no licence, and "decoders" for Dolby Digital that only repack it for digital outputs. So `lcctl`
creates every decoder before it believes in it.

**Decoders from the Store come and go.** Microsoft's extensions for MPEG-2, Theora and others are app packages.
`MFTEnumEx` lists their decoders like all others, but everyone has to install such a package for themselves, and can
remove it. So `lcctl` registers ours for these formats too. Theirs are asked first, because decoders from the Store
are at the front of the list; ours take over where they are missing or refuse a stream. They are recognised by not
having a class identifier (`MFT_TRANSFORM_CLSID_Attribute`).

**Registration works for one user.** Media Foundation reads transforms and byte stream handlers from
`HKEY_CURRENT_USER` too, although `MFTRegister` only writes for all users. Elevated processes do not look there for
classes; they need the registration for all users.

**Some keys are protected.** The machine-wide byte stream handlers for `.mkv`, `.mpg` and other types Windows opens
itself belong to TrustedInstaller. LibreCodecs respects that and leaves them alone.

**Store apps accept decoders of others, but out of process.** A package with the extension `windows.mediaCodec` and
the attribute `AppServiceName` is enough. Windows starts the class behind the app service in a sandboxed
`backgroundTaskHost.exe`, and the media pipeline of the app talks to it. No restricted capability is needed, 10-bit
video in 4K still plays smoothly, and the graphics card is still used. Decoders *inside* the process of the app are
reserved for packages with a capability that Microsoft grants. There is nothing like that for media sources: Store apps
never load ours, however it is registered.

**The enumeration has degrees of trust.** `MFTEnumEx` sorts decoders from the Store first when it is asked to sort.
With `MFT_ENUM_FLAG_SORTANDFILTER_APPROVED_ONLY` it hides those that are neither from Microsoft nor on the list
`MediaFoundation\Transforms\Preferred` below `HKEY_CLASSES_ROOT`. The list of the computer is protected, but
`HKEY_CLASSES_ROOT` also shows what is in `HKEY_CURRENT_USER\Software\Classes`, and that belongs to the user. The
stricter `MFT_ENUM_FLAG_SORTANDFILTER_WEB_ONLY`, for the content of web pages, still leaves them out.

**WIC asks its own decoders first.** When the HEIF Image Extensions of Microsoft are installed, they open every HEIC and
AVIF file, whatever `ArbitrationPriority` or the patterns of other decoders say, and only accept approved decoders for
what is inside. That is why `lcctl install` puts ours on the list of the user. The extensions decide about colours and
transparency themselves: they ignore the latter, and take the BT.601 matrix for BT.709 if the file names it together
with the primaries of BT.709. Without them WIC uses our image decoder, which has neither problem. Removing them for good
is not possible: Paint, for one, installs them again as soon as it opens such a picture.

**WinUI does not draw while the screen is off.** Windows opened by a test are empty then, apart from their frame. It
looks exactly as if the registration had broken something.

**Negotiation decides, not decoding.** The pipeline tries the next decoder when one refuses a media type, but not when
decoding fails later. The H.264 decoder of Windows accepts every H.264 stream and then fails with 10-bit ones, so
nobody else gets a chance. The one for MPEG-2 from the Store does the same with 4:2:2.

**Some decoders of Windows are wrong, not missing.** The one for Motion JPEG uses only every second block of the colours
when a picture has 4:2:2 and the program wants NV12. The one for Apple Lossless leaves surround sound in the order of the
file, so that the centre comes out of the left speaker. We cannot help with files that Windows opens itself.

**A surprise costs a picture.** Matroska files do not say in advance that VP9 or AV1 has 10 bits. The decoder finds out with
the first picture and changes its type. If the program wants NV12, the source reader then puts a converter behind the
decoder, and on an NVIDIA graphics card the first picture out of it is whatever was in the memory before. Our own media
source tells the decoder what to expect.

## Safety

The library parses files from anywhere inside the processes of others. Therefore:

- FFmpeg is configured from a list of what we need. Encoders, muxers, filters, protocols and network code do not
  exist in the library.
- Everything is compiled with Control Flow Guard and marked as compatible with shadow stacks. Imported libraries are
  only loaded from `System32`.
- Exceptions never leave a COM method. Damaged data leads to missing frames or an error, not to the end of the
  process. The tests check that with systematically damaged files.
- Nothing is printed and no files are written. Messages go to Event Tracing for Windows, see
  [Troubleshooting](troubleshooting.md).

## Dependencies

FFmpeg and dav1d are linked statically, with the static C runtime. A program that brings its own FFmpeg does not
notice, and there is nothing to go missing. The versions are pinned by the baseline in `vcpkg-configuration.json` and
by `ports/ffmpeg-decoders/vcpkg.json`.
