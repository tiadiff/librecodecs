# Architecture

LibreCodec is one library, `librecodecs.dll`, with a small tool, `lcctl.exe`, that registers it. Windows loads
the library into whatever program needs a decoder. That decides most of the design: the code runs in processes
that belong to others, next to other code, on files from anywhere.

## The parts

| Folder | Task |
|---|---|
| `src/codecs` | The table of formats, and decoding with FFmpeg: packets in, frames out |
| `src/transforms` | The decoders as Media Foundation transforms (MFTs), and the delivery of frames in memory or as textures |
| `src/source` | The media source, for files Windows cannot open, or opens and cannot play |
| `src/subtitles` | [Subtitles](#subtitles) in the forms that Windows can show, and their way to the player |
| `src/image` | [Photos](#photos), [other pictures](#other-pictures) and [drawings](#drawings) for the Windows Imaging Component (WIC), thumbnails for Explorer |
| `src/properties` | What Explorer shows [about files](#file-properties): how long they take, how large their pictures are, their tags |
| `src/setup` | Which formats are missing on this computer, and the registry |
| `src/dll` | The entry points of the library |
| `src/common` | FFmpeg glue, reading from the streams of Windows, tracing |
| `tools/lcctl` | The control tool with the installation |
| `ports`, `triplets` | How vcpkg builds FFmpeg and other libraries: only what we need, statically linked, with our [corrections](#safety) |

### From a file to the screen

1. A program opens a file. Media Foundation looks for a *byte stream handler* by the extension or the content
   type. For `.flv` that is ours. For `.mp4`, `.mkv` or `.ts` it is one of Windows, but ours is asked before whether the
   file needs to be [rescued](#files-that-need-to-be-rescued).
2. The handler creates a *media source* that delivers compressed samples and describes them with a media type.
3. For every stream the pipeline looks for a transform that takes this type. Ours is asked when Windows has no
   decoder, or when its decoder refuses the stream. Only for Opus, MPEG-4 and H.263 it is the first.
4. `PacketReader` turns samples into packets with exactly one frame each. `VideoDecoder` feeds them to FFmpeg, on
   the graphics card if there is a Direct3D 11 device and the driver supports the stream. If the driver gives up,
   the packets since the last key frame are decoded again on the processor, or on
   [another graphics card](#422-and-444-on-the-graphics-card). `PictureTimes` says when to show each frame, also when the
   source [does not know it](#what-we-had-to-find-out-about-windows).
5. `FrameWriter` copies the frame to a sample in the format the pipeline has chosen. Frames from the graphics card
   stay there. Those in the colours of Dolby Vision are [converted](#dolby-vision) before.

A decoder works as soon as it gets a sample, and accepts the next one exactly when nothing is waiting any more. That
keeps the rules of MFTs simple: a caller is never told to wait and to go on at the same time.

### The table of formats

[`codec_table.cpp`](../src/codecs/codec_table.cpp) is the only place that knows which identifiers a format has. The
decoders, the registration and `lcctl` are all driven by it.

Most formats have many identifiers, because every kind of file brings its own, and Windows may know only some of them.
So `lcctl` looks at each one and registers our decoders for those that nobody else decodes. Where Windows has a decoder,
the *rank* in the table says what happens: ours stays away, as with FLAC and MP3, or waits for the streams the other one
refuses, as with AAC, G.711 and VC-1, or comes first, as with Opus, MPEG-4 and H.263.

Every format also has a private identifier, which only our own media source uses. With it, a stream is certain to get
our decoder. The source gives official names only to what others are known to decode well.

FFmpeg decodes some 500 formats, and nearly all of them are in the table. For most, the private identifier is the only
one: they are marked as *rare* there, because Windows has never heard of them. What is left out is in
[`components.cmake`](../ports/ffmpeg-decoders/components.cmake): formats that need the GPL, lists that name other files,
and streams that do not say what they are. Three patches of the port add what the released FFmpeg does not have: formats
from its later versions, its decoder for AC-4 that is still being reviewed, and one of our own for DNxUncompressed. The
last one also decodes Shorten files while they are read. Nothing in them says where a moment is, so there would be no
other way to jump to it.

### Files that need to be rescued

Windows opens MP4, QuickTime, Matroska, AVI, WAV and Windows Media files, broadcasts and DVDs, AAC and FLAC itself, and
that is best: nobody knows better what its players expect. But the media engine plays nothing at all of a file when one
of its streams cannot be decoded. That happens to more files than one would think: H.264 with 10 bits from anime, or
with 4:2:2 from cameras, AAC with eight channels, MP2 from television in MP4 files, ProRes, FFV1 or WavPack in Matroska
files, FLAC in AVI files, the PCM, the TrueHD and the VC-1 of Blu-ray Discs. It plays others, above all recordings from
television and DVDs, without telling anybody that they have [subtitles](#subtitles), and loses the pictures of
recordings whose [clock starts over](#times-that-start-over).

So a second handler is registered for these types, `RescueHandler`. [`rescue.cpp`](../src/source/rescue.cpp) reads the
headers with FFmpeg and knows what Windows fails with. Broadcasts have no headers in front, so there it reads until
every stream has shown one. If there is nothing Windows fails with, the handler refuses the file, and Windows goes on
with its own. That takes less than a millisecond for sound and Matroska, and three for a broadcast with 14 Mbit/s. An
MP4 film of two hours has long tables, for which it takes 70, about as long as Windows itself. Looking for subtitles
that nobody has announced takes 30 for a broadcast and 60 for a DVD. Streams from the network are refused without
looking at them.

The list in `rescue.cpp` is deliberately one of failures, not of successes: whatever is not on it stays with Windows. The
only exception are broadcasts, for which there is a list of what Windows sees. A broadcast announces each of its streams
with a number for the type and some descriptors, and Windows does not even look at most of the possible ones.
[`program_map.cpp`](../src/source/program_map.cpp) reads these announcements, because FFmpeg does not pass them on.

Real recordings are less tidy than those a program has made. Some receivers leave out the tables with the announcements,
or the clock. Others write packets of 204 bytes, or something in front of the first one. Windows refuses all of these, or
opens them and plays nothing.

In many files a format has another name than usual, such as one of the many of Sorenson's. FFmpeg knows them all, but
the source of Windows hands the name on as it is, and nobody would find a decoder for it. Other programs have left the
place for the headers of a format empty, or have called something H.263 that is not. And some old films have a sound
that nobody can decode any more. A player would refuse the whole file, so `Demuxer` leaves such a stream out, and
people see the film without it.

And with some files, the way in which they were put together is the problem. [`structure.cpp`](../src/source/structure.cpp)
looks for that:

- The frames of a Matroska file may be compressed once more, and Windows only knows two of the four ways to do that.
- In an AVI file the colours of a film with 256 of them may change, and Windows says that they do, but not to which. The
  parts of such a file have names like `00dc` and `01wb`, for the pictures of the first stream and the sound of the
  second. Windows does not see a stream that has other letters, or a wrong number. Without an index it goes from one
  part to the next, and the film ends at the first damaged one, however much is behind it. If the lines of uncompressed
  pictures are longer than these are wide, it does not notice, and everything is askew.
- Copies of compact discs with DTS or Dolby Digital look like ordinary music in WAV files. For Windows they are, and
  that means noise, as loud as it gets. The same happens to numbers with 64 bits, which it takes for twice as many with
  half of that.
- All sounds of a DVD are in one stream, for each language or each kind of amplifier. Windows offers one of them. If
  there are different kinds, it may announce one and deliver another. On the disc of a concert that is LPCM and DTS, and
  what there was to hear was nothing but noise. It also needs the clock of the disc, and some programs only write it
  once at the beginning.
- A film in a QuickTime file may begin with a photo, which has another format than the rest. Windows leaves it all out.
- The recordings of Windows Media Center always come to us. The program is gone, and what it has left in Windows does
  not open recordings that were interrupted, and does not find the pictures in some of the others.

Films with a lock stay with Windows, also if there is a stream next to them that it cannot decode. We could not open the
lock, and Windows can at least say what is the matter.

It also refuses films with the wrong name, such as an MP4 file that is called `.avi`. But most players allow Windows to
ask everybody who might know a file, whatever its name is, and then the right source gets it. The handler sees that in
the flags of `BeginCreateObject()`, and only takes such files where nobody else would be asked.

Subtitles are only worth it when we know every stream of the file, and nothing about it is special. Panoramas,
stereoscopic films and Dolby Vision stay where they are.

### Recordings that nobody has finished

Most files say at the beginning or at the end how long they are, and where in the file each time is. A program that
records can only write that when it is done. If it is interrupted before, or is a browser, which never goes back in a
file, that is missing. Windows plays such a file without a length, and it is not possible to jump in it. So
[`recording.cpp`](../src/source/recording.cpp) looks for what is missing, and these files are rescued too:

- MP4 files for such recordings consist of fragments that describe themselves. FFmpeg finds them one after the other.
- In Matroska and WebM files the frames are in clusters of a few seconds, and each begins with its time. The last one
  says how long the film is. For a jump, `ClusterFinder` looks at the middle of the file, then at the middle of the
  right half, and so on. It takes about 15 steps, however long the film is.
- AVI files without an index are read once from the beginning to the end, and FFmpeg makes one on the way. If that takes
  longer than a second, the rest stays unknown. In this index every picture is a key frame, which is not true for most
  films. So `Demuxer` looks at the first bits of each to see whether it needs others.
- Films without a container, like `.h264` files, do not contain any times. They are read as well, and the pictures are
  counted. If such a film is still not at its end after half a second, the rest is calculated from the data that there
  was for every second so far. A jump to a place that nobody has read yet goes to where it should be, and from there to
  the next key frame. That may be some seconds too far, but takes no time, however large the film is.
- Many other files do not say how long they are either, above all sounds without a container. FFmpeg then calculates it
  from the data that the first seconds need. One in three of these estimates was wrong by more than a twentieth, so
  such files are read in the same way.
- What stations sent over the web with Windows Media has a header that says that nobody knows how long it takes. So has
  every recording of it. But the packets at its end have their times, so these are read first.

All of this is only done with files that are on this computer.

### Films for several connections

When people went online with a telephone, a RealMedia file had the same film several times: for modems, for ISDN and for
those with something better. What somebody has downloaded over one of these connections still lists the streams for all
of them, but there is nothing in the others, and the first one is rarely the right one. So `Demuxer` reads the beginning
of such a file, and only takes the best film and the best sound of those that are there.

The originals, as they were on the servers, have a chunk for every stream, and packets with a header of their own. FFmpeg
does not find any of them. Our port teaches it to read all chunks at the same time.

### Colours and headers that come later

A film with 256 colours has a list of them, and can bring a new one with every picture. Other formats change their
headers in the middle, or have pictures that are only there for others to refer to. FFmpeg hands such things over beside
the packet. In a sample of Media Foundation there is no place for them, so `MediaSource` puts them into two attributes
of its own, `SAMPLE_SIDE_DATA` and `SAMPLE_IS_HIDDEN`, and `PacketReader` takes them out again. After a jump, `Demuxer`
repeats the colours that were last in use.

### Subtitles

`Demuxer` reads subtitles together with the sound and the pictures, and a `SubtitleConverter` brings them to one of the
four forms Windows has a decoder for: SRT, ASS, the pictures of Blu-ray Discs (PGS) and those of DVDs (VobSub).

| In the file | For Windows | |
|---|---|---|
| SRT, WebVTT, text in MP4 files | SRT | with the bold and italic parts |
| ASS | ASS | as it is |
| Teletext | ASS | with its colours and its place on the screen |
| Pictures of Blu-ray Discs | PGS | with [other colours](#what-we-had-to-find-out-about-windows) |
| Pictures of DVB | PGS | because they have more than four colours |
| Pictures of DVDs | VobSub, or PGS | the latter if the file does not tell the colours |

**Teletext** has pages of 25 rows with 40 characters. One of them is for subtitles, and in front of the film only what is
in boxes is seen. [`TeletextPage`](../src/subtitles/teletext.cpp) reads a page as the standards describe it (EN 300 706
and EN 300 472). A character has seven bits, so the same one is an `à` in Italy, a `ż` in Poland and a `ш` in Russia. A
packet of the page says which alphabet it is, or one for a hundred pages, and otherwise the language of the stream. While
somebody writes subtitles for a live programme, a page is sent again with every word. `TeletextConverter` puts the lines
to the left, to the right or into the middle, depending on what they have in common.

A station should announce its pages with subtitles. Many only announce the first page of all, among them Rai 3 and those
of the Netherlands, Poland and Norway that we have tried. So
[`SearchTeletext()`](../src/subtitles/subtitle_search.cpp) looks at twelve pieces of the file for pages that say that
they have subtitles, whose text changes, and has no more than four lines. Others just say that there are none.

**Pictures** of broadcasts and DVDs are decoded by FFmpeg. Everything that is seen at the same time becomes one picture.
On a DVD, the colours and the languages are in an `.ifo` file, which a program from the Store could not even read. But
the pictures tell which colour is which: the outline of the letters touches what is transparent, and their inside does
not. So the former becomes black and the latter white. The places of these pictures refer to a screen of 720x576 or
720x480 points, also when the film has a quarter of them.

FFmpeg only knows the streams of a DVD that it has come across, and in some films nobody speaks for minutes. So
`SearchDvdSubtitles()` looks for them in 32 pieces of the file, and FFmpeg reads a little at each place where one begins,
before it starts with the film.

**The end** of a subtitle has to be known before it is seen, [says Windows](#what-we-had-to-find-out-about-windows). But
teletext, DVB and Blu-ray Discs only say what is seen from now on, until something else comes. So `Demuxer::Read()` keeps
the subtitles that somebody is watching until it has found their end, and those that are there for a long time come in
parts of five seconds. The player should not notice that, also when the file is on a slow disk. So the source reads ahead
whenever it has nothing else to do.

`SubtitleFeed` hands all of this to the player. How it does that is not documented. Players ask the media source of a
file for a service with the identifier `{9BAB4243-E655-4C99-8B02-5CF3656126C0}`, and only the sources of Windows have
it. But there is one that everybody can use: `Windows.Media.Core.MediaStreamSource`, the class for apps that read files
themselves. It accepts subtitles since version 2004 of Windows 10, and with the documented `MF_MEDIASOURCE_SERVICE` it
reveals the media source inside, which has that service. So our source keeps such an object at its side and lets it
answer the players. It has all the subtitles of the file, and a sound for which there never is any data: without another
stream, players could not switch subtitles on and off. The player starts reading a track when somebody chooses it. Until
then, what comes by is kept for a minute, because somebody may want to know what was just said.

After a jump, the subtitle that should be on the screen began before the new place. The index of a Matroska file knows
where it is, so `Demuxer::Seek()` fetches it. In MP4 files every track has an index of its own, and FFmpeg goes to the
right place in each. Teletext is there again as soon as the station repeats the page.

### Languages

Files name a language with three letters, and programs expect two. [`language.cpp`](../src/source/language.cpp) knows
both, and what a track is called where somebody can choose it: by its title, or by the name of the language in the one
of the computer. If that is not enough to tell two of them apart, it adds the other one, or a number.

`DefaultStream()` decides with which sound a film starts. If the file recommends one, it is that one. But broadcasts do
not, and many other files recommend all of them. Then it is the one in the language of the user. A sound on which
somebody describes the pictures is the last choice. On a DVD the languages are not known, but they have numbers, and
the first one is what most discs start with.

The sources of Windows do not look at any of this. Most take the first sound they see. That can be anything: the
stations of Mediaset, for one, announce English before Italian. The one for MP4 and QuickTime files takes the sound with
the most data, and if there is as much in all of them, the last. Large cameras and editing programs write four, eight or
twelve sounds with a single channel each, and nothing is connected to the last ones, so the film was silent.
`RescueHandler` takes a file when Windows would choose another sound than `DefaultStream()`. Only where the others are
the same in another format, like stereo and 5.1, is the choice of Windows as good as any.

### Dolby Vision

Most profiles of Dolby Vision are HDR10 or HLG with instructions on top that make it better, and can be shown without
them. Profile 5, which streaming services use, and its counterpart for AV1 are different: the pictures are in a colour
space of their own, and look purple and green to everybody who does not know that. With each picture comes a list of
instructions. FFmpeg reads it, [`dolby_vision.cpp`](../src/codecs/dolby_vision.cpp) brings it into a form that is easy
to calculate with, and `DolbyVisionConverter` follows it in three steps:

1. Every component gets a new value from a polynomial, one for each range of values. Those for the colours may contain
   products of all three components.
2. A matrix turns the result into the signals of the three kinds of cones in the eye, with the curve of SMPTE ST 2084.
3. The light that belongs to them is turned into red, green and blue with the primaries of BT.2020, and that into luma
   and chroma again.

What comes out is HDR10, as bright as on the screen the film was made on, and is announced as such. The instructions
also say how to adapt each scene to a darker screen. That is left to those who know the screen: Windows does it with
every HDR10 film, but without looking at the scenes.

Three details are not obvious. A value of the components is a number of 10 bits divided by 1024, not by 1023. Luma and
chroma have different sizes, so each needs the other in places where there is none. And a picture without instructions
follows those of the one before.

On the graphics card, a [shader](../src/transforms/dolby_vision.hlsl) does all of that in three passes. The device
belongs to the renderer, which is drawing with it at the same time. So the commands are recorded in a context of our own
and executed at once, after which everything is as before. Where that is not possible, the
[processor](../src/transforms/dolby_vision_cpu.cpp) does the same with SSE2 on all its cores. A picture in 4K takes
0.4 ms on an RTX 4070, 10 ms on the graphics of a Core i7-11700K and 21 ms on its processor. In films made by Dolby, none
of the three was off by more than one step of 1023 from what an exact calculation gives.

### 4:2:2 and 4:4:4 on the graphics card

Cameras record HEVC with 4:2:2 and 10 bits: twice as many colours as in ordinary films, at several times their bit rate.
Programs that record the screen use 4:4:4. The standard calls all of that range extensions. Many graphics cards can
decode them, and since version 26100 the Windows SDK documents how to ask for it. FFmpeg does not do that with Direct3D
yet, so [a patch](../ports/ffmpeg-decoders/hevc-range-extensions.patch) of ours adds it. Drivers have their habits:

- Those of NVIDIA want the longer structure with the new parameters also when there is nothing in it, and show nothing
  but black when a film with fewer bits uses the profile for twelve.
- Those of Intel from before the official profiles have some of their own, with another structure.
- A film with 4:2:0 that only calls itself an extension, but does not use any, goes to the ordinary decoder.
- If a picture has too much data for the driver, as in films without loss, it does not take it, and FFmpeg delivers
  whatever was in the memory. `VideoDecoder` notices that and goes on with the processor.
- Cards of NVIDIA decode 4:4:4 to memory of their own first. They mix that up without a word if our textures do not have
  room for twice as many pictures as the film needs. So they get it. Those that know 4:2:2, from the RTX 50 on, are
  treated the same way as a precaution: there was none to try.
- A picture may refer to eight others at most, and Direct3D has no room for more. But x265 also makes films with nine or
  ten, without a warning. Every card decodes them without an error, and shows something else.
  [A patch](../ports/ffmpeg-decoders/hevc-references.patch) refuses these pictures, so that the processor gets them.

An RTX 4070 and the UHD Graphics 750 of a Core i7-11700K were tried with the 49 streams that the ITU has made for these
extensions, with 178 others for HEVC, and with films from the encoders of NVIDIA, Intel and x265. Whatever we let
them decode has exactly the same numbers as from the processor.

**A card may give up in the middle of a film.** VP9 is another reason for that. In a video call, its pictures get another
size without a key frame, and then refer to some that are not in the new textures. To start again only at the next key
frame would mean a still picture for seconds. So [`PacketHistory`](../src/codecs/packet_history.h) keeps what came since
the last one, up to 64 MB, and the next decoder begins there. It recognises the pictures that somebody has already seen
by their time, or by a number if they have none, and leaves them out. This was tried with 625 films in HEVC, VP9, AV1,
H.264, MPEG-2 and VC-1, whose decoder had to give up 5300 times, at different places. The only one with a gap has 1700
pictures after its key frame, more than are kept.

**Memory** is worth a look, too: a picture in 4K has 25 MB with 10 bits, and 33 with 4:2:2. FFmpeg takes 24 of them for
HEVC, because the standard allows a film to refer to 16. But every film says how many it needs, and in 4K these are
rarely more than six. [Another patch](../ports/ffmpeg-decoders/hevc-surfaces.patch) looks at that.

**Choosing CPU workers.** The automatic caps are four up to 720p, eight up to 1920 by 1088 and sixteen above
that, never more than the reported number of logical processors. CineForm allocates a large working set per frame,
so cap it at four workers. JPEG 2000 above 1920 by 1088 gets twelve: with sixteen, nothing is left for the conversion
of the pictures. In 32-bit programs it gets six, because a film of the cinema in 4K needs up to 140 MB for each. AV2 gets
sixteen above 720p, since every one of them counts as long as dav2d has little assembly for 10 bits. An
explicit positive worker count supplied by the application is not subject to these automatic caps. This does not
change the number of threads of GPU decoders.

**JPEG 2000** leaves everything to the processor, and three quarters of the time go to its arithmetic decoder, in
which each symbol depends on the one before. FFmpeg's decoder is written for all variants of the format at once.
[A patch](../ports/ffmpeg-decoders/jpeg2000-films.patch) of ours adds another one for the variants that films use,
and leaves the others to the code that was there. It keeps the state of four samples and their neighbours in one
word, puts the picture together row by row, and holds in memory only the tile that a thread is working on. The
pictures are the same bit by bit. That was compared for 647 files with all 64 styles of code-blocks, for 3000 damaged
ones, and with the checksums that FFmpeg has for the conformance streams of ISO/IEC 15444-4.

**AV2** is decoded by [dav2d](https://code.videolan.org/videolan/dav2d), which is made by the people who have made dav1d.
FFmpeg does not have it yet, so [a patch](../ports/ffmpeg-decoders/av2.patch) of ours connects the two and teaches
FFmpeg to find AV2 in files. When FFmpeg has something like it, that takes its place.

- **Half of the pictures have no packet.** Encoders send some pictures long before they are shown, because others refer
  to them. In AV1 there is a tiny packet later that says when it is their turn. In AV2 they just wait until all before
  them have been shown, and nothing in the file says when that is. But each has a number, and these count in the order in
  which the pictures are shown. So the time of one without a packet follows from the last two that had one. In 88 films
  of the Alliance for Open Media, all 19,343 pictures came out exactly when they should.
- A stream without a container has no times at all, and ours are those at which the pictures are decoded. The source says
  so with `MT_HAS_DECODING_TIMES`, and then `PictureTimes` hands them out in the order in which the pictures come.
- The number of pictures in an `.ivf` file is of no use: some programs count the pictures and others the packets.
- A film may consist of layers: one for each eye, or one that says what can be seen through. Only the lowest is shown.
- A border that is not meant to be seen is up to the patch, because dav2d leaves that to others.
- The names in MP4 files (`av02` with `av2C`, `au02` with `au2C`) are those of a
  [draft](https://aomediacodec.github.io/av2-isobmff) from December 2026. Windows knows none of them, so
  `RescueHandler` takes all files with AV2.

The pictures of 163 films and streams have the same checksums as those of the reference decoder.

**A second card helps.** If the player's device refuses large 4:2:2 pictures or HEVC Main 12 pictures in 4:2:0,
`VideoDecoder` may find another card in the same computer. This is for pictures larger than 1920 by 1088 pixels
in area, not thumbnails. A card may list HEVC Main 12 but lack a P016 surface for it. The second card must actually
support the format; a rejected stream still goes to the CPU when there are no more cards to try.

`TextureReader` copies through system memory while the next frame is decoded. The decoder can stay one picture
behind outside low-latency mode. A mapped P016 surface for Main 12 carries twelve significant bits in each word,
with U and V interleaved. `PlanarMain12` unpacks them to the exact 12-bit planes of the software path before
output conversion. Sending these two layouts straight through the scaler can give different last bits on NV12.
The player's own textures and the software-only path do not go through this transfer.

| A film in 4K with 4:2:2, 10 bits and 215 Mbit/s | Pictures per second | Time of the processor for each |
|---|---|---|
| UHD Graphics 750 | 197 | 2 ms |
| RTX 4070 with the help of the UHD Graphics 750 | 110 | 8 ms |
| Core i7-11700K | 85 | 137 ms |
| The same before version 0.12.0 | 63 | 186 ms |

**Players get 4:2:0**, because hardly any renderer takes more. `TextureConverter` leaves that to the video processor of
the card. The one of NVIDIA takes the mean of four pixels, the one of Intel every second column. Without a card it is the
job of [`chroma.cpp`](../src/transforms/chroma.cpp) for the common formats, and of FFmpeg for all others. Both keep the
colours where players expect them if nobody tells them anything else: where the left one of two pixels is.

**A player may ask for eight bits from a ten- or twelve-bit film.** Progressive planar 4:2:0 already has one
chroma pair per two columns and two rows. For NV12, reduce the luma and interleave the two chroma planes with the
same ordered dither as the scaler. Count rows on each plane separately, with V three samples ahead of U. There is no
resampling. For large pictures, up to four jobs each take a range of complete row pairs. Tests compare each visible
byte with the scaler in both limited and full range, including narrow pictures and negative input and output pitches.

For progressive 4:2:2 the conversion to NV12 reads planar 10- or 12-bit samples from the CPU or packed Y210
or Y212 from another card. It writes the brightness and keeps
eight rows of chroma in a strip of at most 1024 columns. Starting at the pixel count of Full HD, up to four jobs can
work on separate strips at once (16 KiB of chroma per job). A strip starts on a full dither period; neither the filter
nor its rounding depends on the number of jobs. The same sample is never fetched from the mapped texture twice.
A symmetric bicubic filter and ordered dithering match the normal scaler. The result is checked against
`swscale` for both layouts, down to a strip that ends with just two pixels, also with negative input and output strides.
For 4:2:2, very short pictures and unusual chroma locations keep their previous paths. Both conversions leave
interlaced material to the scaler. The P010 path and other bit depths are unchanged.

### When the computer is too slow

When a player reports a delay through `IMFQualityAdvise2`, the decoder can try to catch up by decoding fewer pictures.
This is experimental. It can reduce the delay, but it can also make motion less smooth. It does not guarantee that
sound and pictures stay together.

[`Lateness`](../src/transforms/lateness.h) sets a fraction of eligible **packets**, not a number of pictures to drop.
For a delay of 10 ms or less that fraction is zero. It rises linearly to one at 50 ms. A new report changes it at once.
The player can also request a drop mode, from zero to three. The larger of the two requests applies. If reports stay at
or above 100 ms for a second, the transform returns `MF_QUALITY_CANNOT_KEEP_UP` in the event flags. The quality manager
can then ask other components for help.

For each selected packet `VideoDecoder` sets `AVDISCARD_NONREF`. FFmpeg decides whether it can omit a picture; a
reference picture may still be decoded and delivered. When decoding moves from a graphics card to another decoder,
`PacketHistory` replays each packet with the same permission. It tracks output separately so a request cannot make an
undelivered reference picture look as though it has already been seen.

For HEVC, a picture that is not a reference in its own temporal layer may still be needed by a higher layer. Only a
picture identified as belonging to the highest layer is eligible. [`TemporalLayer`](../src/codecs/temporal_layer.h)
reads the stream headers and sequence parameter sets. Unknown layers are not eligible. Nor do we request omissions
once we see a missing presentation time, or for AVI with B-frames and times in decoding order. The transform also
protects streams with known Dolby Vision colours or active instructions. Thumbnail generation keeps its own policy.

### Jumping to another place

`Demuxer::Seek()` asks FFmpeg for the last key frame before the wanted time, and then checks what it gets. That is
necessary. In broadcasts FFmpeg finds the time, but not the key frame before it. In a DVD it goes back to the second
group of pictures instead of the first. At the very end of an MXF file it finds nothing at all. And in formats without
an index, such as old ones of RealAudio, it either gives up or stays where it is. So there are several attempts, each
further back, and the last resort is to open the file again and to read it from the beginning. In files of 600 MB a jump
usually takes less than 0.2 seconds, and up to one if the key frames are a minute apart. The first one in an `.flv` file
without a table of key frames takes up to two, because FFmpeg reads everything up to there.

Most decoders of FFmpeg forget everything with `avcodec_flush_buffers()`. A few do not, and are opened again instead;
see `RemembersAfterFlush()`. Sorenson Video 3 would deliver a picture from before the jump, with a time far in the
future, and the renderer would wait for that time.

### Times that start over

Broadcasts and DVDs contain a clock, to which the times of their pictures and sounds refer. It has 33 bits, so it starts
over every 26.5 hours. And where another recording begins in the same file it says anything: because somebody has used
`copy /b`, because there are several films on a DVD, or because a station has switched to another studio. Players do not
mind when it jumps ahead. But pictures from long ago are never shown, also with the source of Windows, so
`RescueHandler` takes such files.

To notice it, [`timeline.cpp`](../src/source/timeline.cpp) reads the clock in ten to twenty places of the file. They are
closer to each other near both ends, where a short recording would be missed otherwise. If the clock says less than
further ahead, it starts over in between. Perhaps it also does where much less time has passed than the data in between
need, so these parts are looked at more closely. For a recording of two hours that takes 15 ms. Only the clock is
trusted when several readings in a row fit together, because a single one may be damaged.

When `Demuxer` opens such a file, a `Timeline` finds out where exactly each part begins. With that the duration is right,
which FFmpeg calculates from the first and the last time in the file. A jump leads to the right part and to the right
place in it. FFmpeg would search for a number that is there several times, or not at all. Holes of more than five minutes
are left out: two recordings from one week should not look like one that lasts for days.

While the file is read, `Demuxer::ContinueTimes()` goes on where the part before has ended. The first stream that starts
over continues without a pause, and all others have to be moved by the same amount, or the sound would not fit any more,
although they do not start over at the same place in the file. Subtitles come so rarely that they only follow the others.
And a single time that does not fit is just damaged: only the second one in a row counts.

Some receivers begin a recording with a few packets that they still had from something else. With these, Windows
believes that a recording of half a minute lasts for a day. `FindBeginning()` recognises them, and FFmpeg does not get
to see them.

When the recordings come from different channels, their streams have different numbers. Then only the first one is
played, by Windows as well as by LibreCodec.

Whoever records a whole channel gets all of its programs in one file, each with a clock of its own. Like Windows,
LibreCodec only plays the first of them.

A time may also be damaged, even the first one of a stream. But streams that belong together are never far from each
other in a file. So one that begins hours away from the others is moved to them. Many pictures have two times, for being
decoded and for being shown. When these are far apart, only the one that fits to the others is kept: players would stop
and wait until the picture is due.

Two other kinds of files need the same. A recording of web radio is an Ogg file in which every song is a part of its
own, and its times go on from where the station was, perhaps hours later. In RealMedia files that were recorded live, the
first second is from the beginning of the event and the rest from its middle. There nobody waits, not even for a minute.

**Others begin late.** A recording of a station on the web has the times of the station, which may have been on the air
for days, and what was cut out of a film has those it had there. The sources of Windows for Windows Media and Matroska
files hand them on as they are, and the player waits in front of a black picture until the time has come. So
`RescueHandler` takes a file whose first frame has a time of more than two seconds. For `Demuxer`, every film starts at
zero. It does not believe the header about the length either, because that may still be the one of the whole film.

All of this was tried with 309 broadcasts and DVDs from the [archive of FFmpeg](https://samples.ffmpeg.org). In eleven of
them the clock does not just go on. Windows has opened six of these so far, lost pictures, showed them in the wrong
order, or did not know how long they are.

### Music that consists of notes

FFmpeg leaves two kinds of music to other libraries. [libopenmpt](https://lib.openmpt.org) plays the files of trackers,
which contain the notes and a short sample of every instrument.
[Game Music Emu](https://github.com/libgme/game-music-emu) plays the music of consoles. Its files contain the program
that played it there, and the library runs that on a processor and a sound chip of its own.

Many of them have all the music of a game. Our [patch](../ports/ffmpeg-decoders/own-formats.patch) for FFmpeg plays one
piece after the other, each for as long as the file says, or for two and a half minutes. Some end earlier than expected.
Then the next one starts at once. There is no way to jump in such a file but to calculate everything up to there. That
is why the sound chip of the Sega Genesis is not the most exact one that the library has, but the one that is 30 times
as fast.

**MIDI files only have the notes**, and nothing that sounds. [`ReadMidi`](../src/midi/midi_file.cpp) finds out which keys
are pressed when, and [`Synthesizer`](../src/midi/synthesizer.cpp) plays them with the instruments in
`C:\Windows\System32\drivers\gm.dls`. Roland made these in 1996, and they are still in Windows, where Store apps can read
them as well. LibreCodec only reads them there and does not contain any. If an administrator has named another file for
DirectMusic in the registry, it takes that one.

The synthesizer of DirectMusic is still in Windows, in `dmsynth.dll`. Nobody has said what it does with these
instruments, so we let it play into memory and measured it, first with an instrument that has nothing but a constant
sound, and then with all of the real ones. Ours does the same, with four differences that can be heard. It finds what is
between two samples with eight of them instead of two, so high tones are not dull and low ones not out of tune. It has a
room with an echo, as the standard asks for. The pedal is only down from half of its way on, also as the standard says,
while a touch is enough for the one of Windows. And if many instruments play at the same time, everything gets quieter
for a moment
([`Performer`](../src/midi/performer.cpp)). The one of Windows cuts off the peaks, which are more than two percent of all
samples in some songs. In 160 songs from the [Lakh MIDI Dataset](https://colinraffel.com/projects/lmd/), we compared how
loud eight octaves are in every quarter of a second: usually, the difference is less than one decibel.

What comes out of this looks like a Matroska file ([`Performance`](../src/midi/performance.cpp)), with the sound without
compression. A second of it comes into being when somebody reads it, which takes about a hundredth of a second. So
nothing else has to know anything about MIDI. To jump, the synthesizer goes through all that is before the place, but
calculates no sound, and takes large steps where nothing changes. For a whole song, that is a few hundredths of a
second. It only plays the last two seconds, because of the echo.

**If somebody sings, this file has pictures too.** The words were subtitles at first, but the media player of Windows 11
does not show any with music: the button for them is grey. Now [`SongScreen`](../src/midi/song_screen.cpp) draws 30
pictures per second in Full HD, with the fonts of Windows. They are not compressed, because then the size of every one
is known before it is drawn, and with that the place of everything in the file. Drawing one takes about a millisecond,
since every line is only drawn once and then put into the picture in its colours.

The files say when a syllable begins, but not when it ends. That can be seen from the notes: in most of them one part
plays what is to be sung, with a note for every syllable. [`ReadLines`](../src/midi/words.cpp) looks for that part and
takes the lengths from it. It finds one in 2,834 of 3,355 songs with words from the collection below. In the others, a
syllable takes until the next one begins, but not more than a second.

Most of these files are old. Some were sent as a text, so that every line feed became two bytes; that can be undone. Others
have lost bytes, and a track does not begin where the one before it ends. In some, nothing happens for hours. All of these
play. Seven of the 17,256 files in that collection do not, and they are no MIDI files at all.

### Photos

HEIC and AVIF are the same kind of file, HEIF, which consists of boxes like an MP4 file.
[`HeifFile`](../src/image/heif_file.cpp) reads what is in it: the images, what is said about each of them, and how they
belong together. [`HeifReader`](../src/image/heif_reader.cpp) makes one picture of that. A photo from a phone is a grid
of tiles, which are decoded on all cores. But an image may also be a part of a larger one, another one turned, or
several on top of each other, and its opacity is an image of its own. It is cut, turned and mirrored in the order in
which the file says it.

FFmpeg can read these files too, and did so until version 0.6.0. But it only knows grids, and ignores what is to be cut
off. So pictures with an odd width had an edge that did not belong to them, and whatever was stored in several pieces or
layers did not open at all.

What the file says about the colours counts more than what is in the compressed picture, because tools that change a
photo only write the former. One thing is not said by anybody: the colours of a picture have half the resolution, and
HEVC puts them to the left of the pixels if nothing else is announced. That is right for films. Old iPhones say that
they are in the middle, as in JPEG, and nobody says the opposite, so that is where we put them.

Phones also store a small version of every photo. For a thumbnail it is enough if it has the same shape and orientation
and is one and a half times as large as needed. A photo with 200 megapixels then takes 14 ms instead of 580. Explorer
takes the colours of a thumbnail for sRGB, so they are converted if the photo has a profile.

Explorer lets several thumbnails be made at the same time in one process, often while something else needs the
processor. If every picture began threads of its own, most of them would only wait for their turn: a notebook with small
pictures in it took up to 20 seconds that way, and now a tenth of one. So [`WorkOnParts()`](../src/image/picture.cpp)
asks the threads that Windows keeps for everybody, and whoever has asked does everything that nobody else has begun yet.
Small pictures are not divided at all.

Pictures without colour need care, also in films. `swscale` takes them for full range whatever they say, and black would
become grey. `WithGreyChroma()` gives them the colour grey, and then they are treated like all others.

### Other pictures

[A table](../src/image/picture_formats.cpp) says how the files of every format are called and how they begin. The entries
for WIC and for Explorer are made from it, and thumbnails use it to tell pictures from films. Targa files do not begin
with anything special, so they are recognised by numbers that make sense. Which `PictureReader` opens a file is decided
[elsewhere](../src/image/open_picture.cpp), because `lcctl` needs the table as well, but not the decoders.

[`CodecPictureReader`](../src/image/codec_picture_reader.cpp) is for formats whose file is what a decoder of FFmpeg takes.
Explorer often only wants to know how large a picture is. Most decoders can tell without decoding it, from the first 256
KiB of the file. That matters for renderings with hundreds of megabytes. JPEG 2000 holds a picture in several sizes, and
for a thumbnail a small one is enough.

**OpenEXR and Radiance HDR** store light instead of colours, and a lamp can be a hundred times as bright as paper. A
screen cannot show that, but should show that it is there. [`RenderLight()`](../src/image/light.cpp) leaves everything
alone that is less than half as bright as paper, and compresses the rest as far as the brightest parts need it. A
picture without anything brighter than paper stays as it is, bit by bit. The exposure is only corrected if nothing could
be seen otherwise, as in measurements of the sky. Whether that is so is decided with the same few pixels for a thumbnail
and for the picture, so that they look the same. Film scans in DPX files take the same way if they contain the density of
the negative.

Renderers also store what a picture is made of: every kind of light, distances, masks.
[`FindExrPicture()`](../src/image/exr_header.cpp) looks for the finished one, which Blender calls *Combined* and others do
not name at all. FFmpeg only decoded the first part of such a file. It also gave up on skies with 32 bits per colour. Our
port contains a patch for both.

**Photoshop** writes the finished picture behind the layers. [`PsdReader`](../src/image/psd_reader.cpp) skips the layers,
which are nearly the whole file, and for a thumbnail also most rows of the picture. If it is not opaque, Photoshop has
laid it on white paper, which has to be taken away again. Inks and Lab are converted with Little CMS. The finished
picture can also be missing. Then there is only a note about that, and a small preview for thumbnails.

**JPEG XL** is read with `libjxl`. Pictures that have lost something can be delivered in the colours of any screen. We ask
for the one the profile describes, because the decoder fails with the profile itself if its curve has no name. All others
keep their numbers and their profile.

**Raw photos** hold what the sensor of a camera has seen, before anything was made of it. Every maker has a format of his
own, and what it means is mostly a secret. But nearly all of them put the finished photo into the file as well, as a JPEG
that the camera would have saved otherwise. [`RawPhotoFile`](../src/image/raw_photo_file.cpp) finds it. Most of these files
are TIFF files, whose [directories](../src/image/tiff_file.cpp) say where it is. The newest ones of Canon are films with one
picture, and the old ones consist of heaps. If only the notes of the maker know the place, or there are none, everything is
searched that does not come from the sensor. For a thumbnail, a smaller version of the photo is taken if there is one.

- One Fujifilm sample has a white 8 by 8 JPEG in place of its preview. Its Exif thumbnail directory still points to
  the photo. For thumbnail requests larger than one block, and only if the primary JPEG fits in that block and has
  no colour profile to apply, we try the JPEG named by that directory. Its length can include zero padding after the
  end marker. The JPEG must fit inside the Exif segment and decode within a limit of 1,048,576 pixels. An unusable
  thumbnail leaves the primary JPEG in place. Full-size reads never take this shortcut.
- WIC asks us about every TIFF file that Windows cannot open itself, so ordinary ones have to be refused. A raw photo is one
  in which a directory describes a mosaic of colours, or numbers with 9 to 15 bits, which only sensors have.
- The format of Adobe (DNG) says how the photo has to be developed, so [`Negative`](../src/image/negative.cpp) can do that
  when there is no finished one. It follows chapter 6 of the specification from the colours of the camera to those of the
  eye, and applies the maps that make up for dark corners and brighten the shadows. With the ProRAW photos of iPhones, the
  result differs from Apple's own by 1 to 2 percent. GoPros compress such files [their own way](../src/image/vc5.cpp).
- In all other formats, [LibRaw](https://www.libraw.org) reads what the sensor has seen
  ([`SensorPhoto`](../src/image/sensor_photo.cpp)), but only when the finished photo is smaller. It knows more than
  a thousand cameras, but not what they do with their photos, and what other programs make of the same numbers always
  looks different. So [`FindLook()`](../src/image/camera_look.cpp) compares the small finished photo with an equally
  small one of the sensor. First it looks for how lines are bent, then in turns for how dark the corners are, what was
  white and how bright everything becomes, and in the end for a matrix that makes the colours the same. If both are
  still not alike, the finished photo is shown after all.
- What is known about the curve contradicts itself, because cameras do not treat all colours in the same way. It must
  not have steps for that reason: in a sky, there is a bit of noise, and everybody would see it.
- Every pixel of a sensor only sees one colour. The others are guessed from its neighbours, along edges and not across
  them. Cameras of Fujifilm have a pattern of their own.
- Cameras remove the grain that photos have when there is little light, so [`ReduceNoise()`](../src/image/noise.cpp)
  does the same. How much there is, it measures where the photo is smoothest.
- Windows also takes photos out of DNG files, but only up to version 1.4, and it is content with the first one it finds.
  That can be a preview with 960 by 720 pixels. Its decoders for TIFF and DNG are asked after ours, because ours has no
  number in the registry (`ArbitrationPriority`). The one for raw photos from the Store is always asked last, whatever
  the numbers say. So [`ImageDecoder`](../src/image/image_decoder.cpp) asks all of them itself, and steps back when they
  show at least four of five pixels.

**DICOM** is what medical devices store. [`DicomFile`](../src/image/dicom_file.cpp) reads the elements, in both byte
orders and with or without their types, and [`DicomReader`](../src/image/dicom_reader.cpp) makes a picture of them. Most
have 12 or 16 bits for something that is measured, like how much of an X-ray gets through. The file says which part of
that becomes the range from black to white (the *window*), and if it does not, the darkest and the brightest pixel do.
Most compressed ones are JPEG in one of its variants, JPEG 2000 or JPEG-LS, and FFmpeg decodes them. The results were
compared with those of `pydicom`: the 177 pictures among its test files are the same, except for how they are rounded.

**GIMP** leaves out the finished picture. [`XcfFile`](../src/image/xcf_file.cpp) reads the layers in every depth from 8
bits to floating-point numbers, and [`XcfReader`](../src/image/xcf_reader.cpp) puts them together from the bottom to the
top. There are two sets of ways to mix colours: those before version 2.10, which work with the numbers for the screen,
and the new ones, which work with light ([`blend.cpp`](../src/image/blend.cpp)). A picture of 100 megapixels with 20
layers would not fit into memory, so it is done in horizontal bands. **Krita and OpenRaster** put a finished picture
beside the layers. The files are archives, like those of [many other programs](#previews-of-other-programs).

**DDS** files contain textures the way graphics cards want them, mostly compressed in blocks of 16 pixels.
[`DdsReader`](../src/image/dds_reader.cpp) leaves these to [bcdec](https://github.com/iOrange/bcdec). A texture is there
in several sizes, which is good for thumbnails. Many games use the opacity for something else, like how much something
shines. If it is zero everywhere, it is ignored, because then nothing could be seen. Windows opens BC1 to BC3 itself,
but only [if nobody is asked before](#what-we-had-to-find-out-about-windows). So the patterns in the registry leave
these out, except for cubes, of which Windows only shows one side.

Photos opens JPEG XL as soon as there is a decoder, because Windows knows the format. The same goes for raw photos. For
most of the others Windows has no program. But the photo viewer of Windows 7 is still there, only registered for TIFF,
and shows whatever WIC can decode. So Explorer opens them with it, unless another program is responsible. Their size is
read by the property handler that Windows has for photos.

Many names stand for pictures that Windows can decode, but does not know under this name, such as `.mpo` for two photos
in one file. [A second table](../src/image/picture_formats.cpp) has those. There, only the names are registered,
together with the thumbnails and properties of Windows. Files with the wrong name come to our thumbnails as well,
because Explorer believes the name. If none of our readers knows them, the thumbnails of Windows are asked.

### Drawings

An SVG file is a text that describes shapes. [`SvgReader`](../src/image/svg_reader.cpp) leaves the drawing to
[LunaSVG](https://github.com/sammycage/lunasvg), and only does two things itself. It unpacks compressed files, and it
writes out the abbreviations that Adobe Illustrator defines at the beginning. Most drawings are icons for 16 or 24
pixels, but whoever opens one wants to see more, so they get at least 1024. Many are black and have no background.
Nobody would see them in the dark design of Windows, so in a thumbnail they get a white one, and bright ones a dark one.

Drawings can do more than other pictures, and not all of that is welcome in Explorer. Our patches for
[LunaSVG](../ports/lunasvg/untrusted-files.patch) and the [library below it](../ports/plutovg/drawings.patch) take care
of that:

- A drawing can contain another picture by naming its file. That is never opened. It could be on another computer, which
  would hear of everybody who only looks at the folder, and Windows would even try to log on there.
- It can use a part of itself again, which uses another part, and so on. After 30 steps, that is more than anybody could
  ever draw. So the work is counted, and nothing is drawn after 20 seconds, or if it needs too much memory.
- A line can have millions of dashes, or lead to a place that is not even a number. The library would divide it into
  shorter ones until there is no memory left. So what is a million pixels away is moved closer, where nobody sees it
  either, and a line with too many dashes has none.

**Adobe Illustrator** stores its files as PDF documents with more inside, and Windows has a component that draws those,
`Windows.Data.Pdf`. [`IllustratorReader`](../src/image/illustrator_reader.cpp) lets it draw into the memory of a
processor instead of a graphics card, which takes about 50 ms, a thumbnail even less. WIC would now ask us about every
PDF document, if a program takes one for a picture. So only those are opened that name Illustrator in their first 16
KiB. Without paper, one can see what is on a page. If that is nothing, the next page is shown, and if nearly everything
is white, the paper becomes dark.

Thumbnails are different: there, everybody wants to see the first page of any document. It is drawn with 1024 pixels and
made smaller afterwards, because Windows leaves out parts of very small letters. Whether a page is empty is seen in the
same picture, so Windows only has to draw it once. This was tried with 1133 documents that the developers of Firefox
have collected because something was wrong with them, and 1085 have a thumbnail. Two keep Windows busy forever. Nobody
can stop it then, so the work is done on a thread of its own, and after eight seconds we go on without it. One makes the
component crash, which only ends the process in which Explorer lets thumbnails be made.

### Previews of other programs

Nobody but AutoCAD can show a drawing of AutoCAD, but it puts a small picture into every file, and so do most programs.
[`OpenPreview()`](../src/image/previews.cpp) knows where. It is only asked for thumbnails. WIC and players do not hear
of these files, because a viewer for photos is no good place for a drawing or a letter.

Many of them are archives, and only the name of the picture in them is different
([`ZipFile`](../src/image/zip_file.cpp)). A comic has none, so the first page has to do. It may also be packed by WinRAR
or 7-Zip, whatever its name says, and [libarchive](https://www.libarchive.org) knows how
([`ReadFirstPage()`](../src/image/comic_file.cpp)). A book says in its description which picture is the cover, those for
the Kindle in a list with a number for everything. The others have formats of their own, of which most is unknown. But
the picture is easy to find, because it is a PNG file or a bitmap:

- Since 2015, SolidWorks writes pieces that look like those of an archive. The two halves of every letter of their names
  are exchanged, and there are also pieces that only look like one. So a picture has to begin and end like one.
- Older versions of it, Inventor, Revit, 3ds Max and Publisher use the storage of old Office documents, which Windows
  can read. 3ds Max has a drawing of Windows there, with a bitmap inside.
- InDesign, Illustrator and EPS describe their files in a language of Adobe (XMP), and one of the descriptions is a
  picture. In a file of InDesign, it is behind the pages, and the first two pages say how many there are.
- Clip Studio Paint and older versions of Sketch store a database. The picture is spread over many pages of it, and each
  one names the next. That is all we read of SQLite.
- Blender and Rhino store the pixels without any format. Most files of Rhino have them packed.
- CATIA, NX and Creo put a JPEG file somewhere into their own formats, which only they know. The first one is right,
  except for the name of the maker of NX, which is much wider than high. In drawings of CATIA it is the last one, behind
  the pictures that somebody has inserted.

This was tried with 459 files of 35 programs that others have put on GitHub: 366 have such a picture, and it is shown.
Of 248 parts, machines and drawings by CATIA, NX, Creo and Solid Edge, 243 have one. If the program is installed, its
own thumbnails stay.

### Documents

Nothing in Windows knows what is in a document of Office, but everybody who has written one knows how it looks. In a
thumbnail, it does not have to be the same to the last letter. What matters is that one recognises it: by the title, the
logo, the colours of a table, and by where everything is. [`src/office`](../src/office) does that in two steps.

**Reading.** Since 2007, documents are archives with texts in XML, and each of them has a list of the others that it
uses ([`Part`](../src/office/package.cpp)). There is one reader for each program: [Word](../src/office/word_file.cpp),
[Excel](../src/office/workbook.cpp), [PowerPoint](../src/office/slides.cpp) and [Visio](../src/office/diagram.cpp).
Before that, every program had a format of its own, which only consists of numbers
([Word](../src/office/old_word_file.cpp), [Excel](../src/office/old_workbook.cpp),
[PowerPoint](../src/office/old_slides.cpp)), but their [drawings](../src/office/old_drawing.cpp) were already the same.
Excel can still store the cells of a new document in such a way, because that opens faster (`.xlsb`,
[`binary_workbook.cpp`](../src/office/binary_workbook.cpp)). The [Rich Text Format](../src/office/rich_text.cpp) knows
what Word knew at that time, and says it with words between the letters. All of these formats have been published by
Microsoft.

- Hardly anything is said where it is needed. A title in PowerPoint can get its colour from the slide, its layout, its
  master or the theme, and a paragraph in Word from a style that is based on another one, or from the table around it.
- What a cell of Excel shows depends on its format, such as `#,##0.00;[Red]-#,##0.00`
  ([`number_format.cpp`](../src/office/number_format.cpp)). The results of all formulas are in the file, so nothing has
  to be calculated.
- There are more than 200 shapes with names, from an arrow to a gear, and the same ones in all programs
  ([`outlines.cpp`](../src/office/outlines.cpp)).
- Office can store a picture of the first page, which is better than ours. But other programs that change a document
  keep the old one. So it only counts if everything in the archive has the date that Office writes. The thumbnails that
  Office itself registers do nothing else than show that picture. So ours take their place, and give it back when
  LibreCodec is removed.

**Drawing.** [`PrintedPage`](../src/office/page.cpp) is a sheet of paper. It remembers all letters, lines, areas and
pictures, and Direct2D draws them in any size. [`Typesetter`](../src/office/letters.cpp) puts letters into lines. Office
brings fonts that Windows does not have. Others take their place, with a size and a space between the words that let
lines end where they should. [`Flow`](../src/office/flow.cpp) puts paragraphs and tables one below the other, around the
pictures, until the page is full.

This was compared with PDF files that Office has made of 118 of these documents, and with the pictures that PowerPoint
stores in older presentations.

**OpenDocument** (`.odt`, `.ods`, `.odp`), the format of LibreOffice, is the same for texts, tables and slides, and each
of them can be in the others. So [`OdfPainter`](../src/office/odf_painter.h) draws whatever it finds, and
[`OpenOdfFile()`](../src/office/odf_file.cpp) only knows what a page is in each of them. Shapes bring formulas that say
where their corners are, so none of them has to be known. In every document, there is a picture of its first page with
256 pixels. Nothing can be more exact, so it is taken if it is large enough, and from the same second as the text.

**Pictures recorded by Windows** (`.wmf`, `.emf`) are in many documents, and Windows draws them again
([`metafile.cpp`](../src/office/metafile.cpp)). They say nothing about opacity. So they are drawn on white and on black
paper, and what looks the same is there. Old ones do not know how large they are, only the header in front of them does,
so that becomes their first order. Many have a second version for GDI+, which has soft edges and is drawn much faster.
But GDI+ has a thread of its own, and waiting for its end after every picture took most of the time in a drawing of
Visio. So it stays until the document is finished (`MetafileSession`).

**What was printed into a file** (`.xps`) is a description of paper as well, and Windows has a component that draws it
([`printed_file.cpp`](../src/office/printed_file.cpp)). Hancom Office stores a picture of every document. If another
program has left it out, the first words of the text are beside it, and these are shown.

### Letters, invoices and what is signed

These use the same paper, but nobody has designed them, so [`simple_page.cpp`](../src/office/simple_page.cpp) says what
their letters look like, and how people are shown.

**Letters** consist of parts that can have parts again, and each one says how it was made safe for its journey
([`mail.cpp`](../src/office/mail.cpp)). Outlook stores the same things in the format of old Office documents. Most texts
were written for a browser. [`ReadWebPage()`](../src/office/web_page.cpp) makes the same paragraphs and tables out of
them that a document of Word has. It only knows what programs for mail understand, and that is little: tables, colours,
pictures, and looks that have a name at the beginning. Pictures have to be in the letter. There is no code that could
get one from a website, and that is on purpose: whoever has sent the letter would see that somebody has it on the
screen.

**Invoices** exist in three formats, and [`invoice.cpp`](../src/office/invoice.cpp) has a reader for each and one sheet
of paper for all. The words beside the numbers are in the language of the seller. The name of these files ends with
`.xml`, and so does that of many others. So the first element has to say that it is an invoice, and Explorer keeps the
usual icon for the rest.

**People and dates** ([`cards.cpp`](../src/office/cards.cpp)) are lists of names and values. A calendar also tells the
rules of its time zone, which are left out: the times are shown as somebody has written them.

**What is signed** is in an envelope with the signatures ([`signed_file.cpp`](../src/common/signed_file.cpp)), sometimes
in several, and any file can be inside. So the thumbnail provider takes it out before it does anything else, and goes on
as if somebody had asked for that one. Nothing is said about whether the signature is right, because that needs a
connection to those who have given it.

### Models

Models have no picture, but they can be drawn. [`ReadModel()`](../src/image/model_file.cpp) makes a list of triangles
from what is in `.stl`, `.obj`, `.ply` and `.3mf` files, and [`ReadGltf()`](../src/image/gltf_file.cpp) does so with
`.glb` files, whose surfaces also have pictures and may be glass. For the many versions of `.fbx` files, there is
[ufbx](https://github.com/ufbx/ufbx). [`ModelReader`](../src/image/model_reader.cpp) draws all of them without the
graphics card, which takes some hundredths of a second for most, and gives the same result everywhere.
Every spot of a canvas that is three times as fine as the thumbnail remembers what is closest there. In the end, edges
become darker, as in a drawing.

**STEP** files have no triangles. They describe parts like the programs for construction do: with planes, cylinders,
cones, spheres, rings, splines, and what a curve leaves behind when something moves or turns it. Every face is a piece
of such a surface, and other curves say where it ends. [`ReadStep()`](../src/image/step_file.cpp) looks for these curves
on the surface, where two numbers describe every place. So each face becomes a flat drawing. That is cut into strips
from one corner to the next, and these are put back onto the surface. Neighbours do not have to fit together exactly in
a thumbnail, so this does not need one of the large libraries for construction. A face that nobody can draw is missing,
which is better than nothing. How the parts are put together is described by a chain of five other things, and some
programs write down the two ends of it the other way round.

**IGES** is older than STEP, and its files look like punched cards. But everything in them has a counterpart, so
[`ReadIges()`](../src/image/iges_file.cpp) writes a STEP file in memory and has that read. Only surfaces without edges
are drawn right away.

**Buildings** (`.ifc`) are written in the same kind of text as STEP files
([`step_text.cpp`](../src/image/step_text.cpp)), but they consist of walls, windows and pipes, each with a place and a
body. Most bodies are an area that was pulled through the room ([`ReadProfile()`](../src/image/ifc_curves.cpp)), and
others are cut out of them: a window out of a wall, and everything above the roof. So a body is not only a surface, but
also knows of which blocks it consists, none of which goes inwards ([`Solid`](../src/image/solid.h)). A block cut by a
plane is always two blocks again, and where the tool ends inside of one, there is a new side: that is why one can see
how thick a wall is. Round faces, which only newer files have, are written as a STEP file, and `ReadStep()` does the
rest. [`ReadIfc()`](../src/image/ifc_file.cpp) also has to decide what belongs into the picture. The holes and the air
in the rooms are products as well. The ground can be a whole valley, of which only a part around the building stays, and
small things that are far away from all others are marks for surveyors. Hundreds of beams can have the same body, which
is only read once, no matter whether they say so in a list of shapes or just name it.

Models for the screen in older formats have a scene, in which the same thing can be at several places:
[COLLADA](../src/image/collada_file.cpp) and [X3D](../src/image/vrml_file.cpp) are written in
[XML](../src/common/xml.h), and VRML says the same with brackets. [Others](../src/image/simple_models.cpp) only are
lists. Where a format says which edges are sharp, [`AddSurface()`](../src/image/model_builder.cpp) makes the others
round. Faces with many corners can go inwards, which `FaceSplitter` takes care of.

**USDZ** files are archives with pictures and a scene in one of the formats of Pixar.
[`UsdLayer`](../src/image/usd_layer.h) reads both of them, the text and the one with numbers, whose parts are
compressed. In the second one, everything is in one list, and other lists say where in the tree it belongs.
[`ReadUsd()`](../src/image/usd_file.cpp) goes through the tree: things can refer to others, also in another file of the
archive, have several variants, and be moved by a skeleton. If there is a film, only its beginning counts. Colours are
stored as light and not as eyes see them.

**DXF** files consist of lines, circles and splines with the numbers of a palette as colours.
[`OpenDxf()`](../src/image/dxf_reader.cpp) puts them on white paper. What is white there becomes black, because the
programs have a black background. Parts that are used several times are only written down once, also in each other.
Letters are too small to be read in a thumbnail, so there are bars instead of them.

- STL and OBJ do not say what they are. A binary STL file is one if its length fits the number of triangles, and an OBJ
  file if its first lines begin with the right words. Compilers call their files `.obj` as well.
- For printers, the third axis goes up, and for the screen, mostly the second one. PLY files have both, and nothing in
  them says which. But something that only stands on a flat bottom when it is turned probably has to be turned.
- Figures for virtual worlds (`.vrm`) are `.glb` files that say what each of their bones is. They look away from us and
  hold their arms out, so that others can move them. [`ReadGltf()`](../src/image/gltf_file.cpp) turns them around and
  lets the arms down.
- [Scans](../src/image/cloud_file.cpp) often consist of points without any surface. They become dots, which are the
  larger the fewer there are, and their neighbours tell how the light falls on them.
- What is half transparent covers only some of the spots of a pixel, so nothing has to be sorted.
- One of five `.glb` files from the web is packed, mostly with [Draco](https://github.com/google/draco) and otherwise
  with [meshoptimizer](https://github.com/zeux/meshoptimizer). Both unpack them for us. But `.gltf` files that leave
  everything to other files stay closed: whoever makes a thumbnail only gets this one.

### Scans that look like photos

A Gaussian splat is a small cloud with a colour, a size along three axes, and a direction. Millions of them look like
the photos from which a computer has learned them. [`ReadSplats()`](../src/image/splat_file.cpp) knows six formats,
which all store the same numbers with more or fewer bits. [`SplatReader`](../src/image/splat_reader.cpp) sorts them by
how far away they are. Seen from one side, every one is an ellipse, and it covers what is behind it a little. What is
smaller than a pixel becomes fainter instead, so nothing flickers when the picture is small.

Whoever scans something also scans what is around it, though with few splats. So only those count that are not much
farther away from the middle than most others. A small picture is drawn first, which tells how large the real one has to
be. Rooms are seen from outside, because nobody knows where the camera was.

### Diagrams, circuits and maps

All of these say where something is, and every program has its own words for the same things.

**Boxes and lines** ([`src/diagrams`](../src/diagrams)) are drawn on a [`Canvas`](../src/diagrams/canvas.h). That is a
sheet of paper which becomes as large as what is on it, and it keeps lines thick enough for a small picture.
[diagrams.net](../src/diagrams/graph_model.cpp) gives every cell a style of up to fifty words, and only writes down
where a line goes if somebody has moved it. Otherwise, it leaves a box where the other one is, and turns in the middle.
Shapes that belong to one diagram are described in it, packed into a word. Those of the large libraries are not. In
[BPMN](../src/diagrams/process_map.cpp), one part of the file says what there is, and another one where it is. Without
that, nothing can be drawn. [yEd](../src/diagrams/graphml_file.cpp) brings the pictures of its symbols along.

**Circuits** ([`src/electronics`](../src/electronics)) use the same paper with another scale
([`Plan`](../src/electronics/plan.h)). KiCad writes brackets in brackets, EAGLE uses XML, and factories get one Gerber
file for every layer, whose lines are drawn with tools. A [`Board`](../src/electronics/board.h) has the colours of a
real one, and the parts have the outlines that are printed on it.

**Maps** ([`atlas_file.cpp`](../src/image/atlas_file.cpp)) are lists of corners. If they are degrees, they are put onto
a flat map as on the web, unless most of the world is there. The map begins where nothing is for the longest way, so
that countries on both sides of the Pacific stay together.

**Molecules** ([`src/chemistry`](../src/chemistry)) are the other way round: the files say where the atoms are, and
their best side has to be found. [`View`](../src/chemistry/molecule.cpp) looks for the three directions in which they
are spread most and least. Most files do not say which atoms are connected, but their distance does. The chain of a
protein is a ribbon through one atom of each part, and it is as wide as the direction of another atom says. If a drawing
is flat, [`DrawFormula()`](../src/chemistry/formula.cpp) draws it as chemists do, and adds the hydrogen that nobody
writes down.

**Scanned books** (`.djvu`) have three layers in every page: a sharp one that says where ink is, and two blurred ones
with the colours of the ink and of the paper. [`djvu_layers.cpp`](../src/image/djvu_layers.cpp) unpacks them as the
published description says, and letters that are on several pages are only stored once.

### What machines get

[`DrawingReader`](../src/image/drawing.cpp) draws lines and areas for everything that is flat. Who asks it says what
they mean, and whether they are ink or threads.

**Embroidery.** Every maker of machines has a format of its own, and none of them has ever been published. What is known
about them comes from [pyembroidery](https://github.com/EmbroidePy/pyembroidery) and
[libembroidery](https://github.com/Embroidermodder/libembroidery). In 1787 of 1811 files,
[`OpenEmbroidery()`](../src/image/embroidery_reader.cpp) finds the same stitches as the first of them, and in most of
the others, the same embroidery in another format shows that ours are right. Most formats only say how far the needle
goes next, in tenths of a millimetre, and when to change the thread. Some have the number of the thread in the shop.
Half of the formats do not say what they are, so the name of the file has to: Explorer hands it over. Others use the
same names, and any text would become a tangle. So stitches need to have small numbers, the header has to look like that
of all 1876 files, and everything has to end where it should. A thread shines more in some directions than in others,
and has dark edges, which makes the parts of a picture look different even in one colour.

**Instructions.** [`OpenToolPath()`](../src/image/toolpath_reader.cpp) follows the machine through a text with orders
such as `G1 X10 Y20 E3`. If plastic comes out of a nozzle, every line becomes a box, and a model consists of them. Only
the top and the side in front are there, because nobody sees the others. The nozzle is cleaned before a print, and a
line goes around it. Newer programs say so in remarks. Otherwise, it is a line on which nothing stands, and which has
nothing beside it. If nothing comes out, the lines are drawn as they are seen from above. If they were so close to each
other that all would be black, they are as wide as their distance. So a photo for a laser looks like a photo, and a
relief like one with a light on it. Variables and loops, which some machines know, are not calculated.

**Plotters** ([`OpenPlot()`](../src/image/plotter_reader.cpp)) have pens instead, and orders with two letters such as
`PD100,200`. Printers for large plans understand the same ones between others that are only for them, and those are left
out. A file can choose how long a step is, and does so again whenever something has a scale of its own, like the curve
of an instrument in its frame. What it says about how the paper lies is only for the plotter: whoever looks at the
drawing wants to read it. Letters are left out, because every plotter has its own, and so is everything behind the first
sheet.

**Ways.** [`OpenTrack()`](../src/image/track_reader.cpp) reads what watches and phones write down, and puts it on a map
without anything else on it. It is stretched like all maps on the web, so that every angle is right.

### Apps and games

An app for Android is an archive, but the text that says which picture is its icon only has a number for it. Another
file says what the number stands for on every kind of screen, and both are in formats of their own, which
[`OpenAppIcon()`](../src/image/app_file.cpp) reads. If there is a finished picture that is large enough, it is the one.
Otherwise, the icon consists of a background and something in front of it, and phones only show the middle and cut the
corners off. Drawings describe their shapes as SVG does, so they become one. Some stores put several apps into another
archive, and the first of them has the icon.

Extensions of [browsers](../src/image/previews.cpp) and mods for Minecraft are easier: they have a list with the name of
the picture. Every loader of mods wants its own list, so there are five. Apps for iPhones and those from the Microsoft
Store name their icon as well ([`package_icon.cpp`](../src/image/package_icon.cpp)), but there are several of it in
different sizes, whose names only begin like that. The PNG files of Apple have their colours the other way round and
lack a part, so they are repaired first.

Packages for Unity contain a small picture of everything in them, and up to four of these are shown together. A file of
the Unreal Engine is one thing, and its picture is behind a list that says where
([`game_file.cpp`](../src/image/game_file.cpp)).

A game made with Scratch says who is on the stage, and where. [`OpenStage()`](../src/image/scratch_file.cpp) draws
everybody as large as they are and in their direction, those in front last. [`Collage`](../src/image/collage.cpp) puts
pictures on top of each other for both, the games and the icons.

**Minecraft.** What somebody has built is a long list of numbers, each of which stands for a block
([`block_build.cpp`](../src/image/block_build.cpp)). The pictures of the blocks belong to the game, so
[`LookOfBlock()`](../src/image/block_looks.cpp) finds out from the name which colour a block has and how much space it
fills. That also works for blocks that somebody else has invented. Only sides next to air are drawn. The largest files
have 260 million blocks, most of which are air, so they stay packed and whole words of zeros are skipped. Models of
[Blockbench](../src/image/blockbench_file.cpp) bring their own pictures. They are so small that they are enlarged first,
because one should see their pixels.

## File properties

Explorer shows how long a film takes and who made some music, and people sort and search by that. For every extension
Windows asks a *property handler*, and it has none for most of the files that only we open. So ours is registered for
those, and for no others. [`DescribeFile`](../src/properties/file_properties.cpp) says what the media source knows about
the streams, so that Explorer and players never disagree about the length. The tags come from FFmpeg, which has the same
names for them in most formats. How many bits a stream takes is often only what somebody has asked the encoder for. So
the pictures get what the sounds leave of the whole file.

Thumbnails are made in a process of their own, but property handlers run inside Explorer. A file that is damaged in a way
that nobody has thought of would close all windows and the taskbar, and again whenever somebody opens the folder. So
[`PropertyHandler`](../src/properties/property_handler.cpp) reads nothing itself. It has Windows start a `dllhost.exe`
with a second object, `CLSID_PropertyReader`, hands the file over to that one, and copies what it has found. The first
file takes some 40 ms more for that, all others a few, and the process ends some seconds after the last one. If it does
not survive a file, that file has no properties, and the next one starts another process.

Which properties are shown is written in lists, and those belong to an extension as well. Music gets the ones that Windows
has for FLAC, and films those for Matroska. If there is a cover in the music, it is also the thumbnail. The media player
of Windows 11 only looks for a title and a cover in the formats it knows. For all others it shows the name of the file,
and asks neither the handler nor the media source.

### What a double click does

The media player of Windows 11 says that it opens the formats it knows, and Windows asks for a program for all others. But
it plays those as well when it is told to. Every app from the Store has a name in the registry for the files it opens,
such as `AppXqj98qxeaynz6dv4459ayz6bnqxbyaqcs`. `OfferPlayer` looks it up beside `.mkv` and `.flac`, and writes it beside
the extensions of our formats, where programs say what they can open (`OpenWithProgids`). If it is the only one there,
Windows starts it right away. The choices of the user and other programs come first. Clipchamp does not count: it offers
to open Flash and RealMedia, but it is an editor. The text beside the name says that it comes from us, so that the
removal takes away nothing else.

`OfferViewer` does the same with the photo viewer and pictures. Both are a part of the user setup, because only the user
knows who opens a file: apps from the Store are entered for everybody separately, and updates are installed by Windows
itself, which has no apps. Version 0.15.0 still entered the viewer for the whole computer. In a trial with Windows 10,
the update from it found nobody who opens HEIC and raw photos, and moved ten types from Photos to the old viewer.

An offer is not always enough. In Windows 10, the type `.dds` has a name (`ddsfile`), but no program belongs to it. Then
Windows says that there is none, whatever is offered. For such types the viewer takes the place of the name, only for
this user, and the name comes back when LibreCodec is removed. All others keep an empty place, so that a program that is
installed later can enter itself.

## Updates

An installation for all users has two tasks in the folder `LibreCodecs` of the Task Scheduler. `lcctl install` creates them
in [`schedule.cpp`](../tools/lcctl/schedule.cpp), and replaces them with every version.

**Update** runs `lcctl update --scheduled` once a day with the rights of Windows itself, some time after noon, or soon
after the computer is there again. [`update.cpp`](../tools/lcctl/update.cpp) does this:

1. It asks where `releases/latest` of the repository leads. GitHub leaves out tests there, because the workflow publishes
   them as pre-releases, and a version with a hyphen is not accepted anyway. This does not need the API of GitHub, which
   only answers 60 questions an hour from one address, however many computers share it.
2. It goes on if that version is newer than the one in `HKEY_LOCAL_MACHINE\Software\LibreCodecs`. So there is never a way
   back to an older one. It waits if the connection has a data limit.
3. It downloads `SHA256SUMS.txt` and the archive into `C:\Program Files\LibreCodecs\Update`, where only administrators can
   write. Otherwise another program could replace the files before they run. The checksum has to match.
4. It unpacks the archive and runs `lcctl install --all-users` from it. Every version installs itself, because it knows
   best what it needs. That loads the new library first to see whether it can, and copies all files before it replaces
   one. Files that are in use are moved away, so nobody has to close a program.
5. The task ends with the code of the error if there is one, and `lcctl status` shows it.

**User setup** does what Windows keeps for every user separately, such as the list of decoders that Store apps accept. It
runs when somebody logs on, and the update starts it for everybody who is logged on already, with the rights of that user.
The list says for which version it was made, so most of the time there is nothing to do. The task creates an
[object of the library](../src/setup/user_setup.h) instead of starting a program, because a program with a console would
show its window for a moment. Whoever has removed LibreCodec only for himself with `lcctl uninstall` is left alone.

An update is as trustworthy as the releases of the repository. The connection is encrypted, its other end has to prove that
it is GitHub, and the address is a part of the program. But whoever can publish a release there can run a program on
every computer with LibreCodec. The checksums only show that a download is complete.

Installed versions find the next one by its names. These have to stay as they are, or computers with old versions stay
behind: the address of the repository (GitHub redirects if it gets a new name, unless somebody else takes the old one),
tags like `v0.15.0`, `HEVC-HEIC-and-More-LibreCodec-0.15.0.zip` and `SHA256SUMS.txt` in the release, and
`lcctl.exe install --all-users` in the archive. [tests/updates.ps1](../tests/updates.ps1) lets a computer of GitHub update
itself from releases made up for that, from damaged ones, and from the real one. After every release, another one starts
with the version before it.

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

**So do media sources.** The Web Media Extensions, which come with Windows 11, bring one for Ogg. Programs that accept
components from the Store get it before ours, whatever the registry says, and the media engine always does. It
recognises these files by their content, not by their names. A few videos with Theora fail there, like the trailer of
Sintel, which plays when ours is asked.

On Windows 10 22H2, Web Media Extensions 1.0.20875.0 handed us six Opus channels at 48 kHz and a speaker mask of
`0x3f` but no `MF_MT_USER_DATA`. For the same packets in Matroska, Windows supplied all 27 bytes of `OpusHead`.
Restoring those bytes alone made the decoder accept the Ogg packets. The mask says which speakers exist, not which
coded channel goes to each one. Even two valid maps with left and right exchanged have the same mask. The header
also carries the pre-skip and output gain. Rather than invent them, `lcctl probe` reports the missing map when the
reader cannot select a decoder for multichannel Opus. See [RFC 7845, section 5.1](https://www.rfc-editor.org/rfc/rfc7845#section-5.1).

**The source for broadcasts does not survive a new clock.** Where the clock in a `.ts` or `.m2ts` file goes back, the
pictures end, also when the stream announces it as the standard asks for. In a `.vob` file some are missing, and others
come in the wrong order. Nobody has to do anything wrong for that: the clock goes back every 26.5 hours, so it does in
one of 13 recordings that last two hours.

**It only looks at the first 4 KiB of a file.** There have to be ten packets of a broadcast in a row, each with 188 or
192 bytes, or a pack of a DVD. Video CDs begin with sectors of zeros, so Windows does not know them. Without the tables
of a broadcast it fails with `E_UNEXPECTED`, and without a clock it says that the film is over at once.

**Registration works for one user.** Media Foundation reads transforms and byte stream handlers from
`HKEY_CURRENT_USER` too, although `MFTRegister` only writes for all users. Elevated processes and Store apps do not look
there for classes; they need the registration for all users.

**Some keys are protected.** The machine-wide byte stream handlers for `.mkv`, `.mpg` and other types Windows opens
itself belong to TrustedInstaller. LibreCodec respects that and leaves them alone.

**Store apps accept what the user has approved.** In their processes Media Foundation only loads components from
packages, and those that are named in two lists below `HKEY_CLASSES_ROOT`: `MediaFoundation\Transforms\Preferred` for
decoders and `MediaFoundation\MediaSources\Preferred` for media sources. The lists of the computer are protected, but
`HKEY_CLASSES_ROOT` also shows what is in `HKEY_CURRENT_USER\Software\Classes`, and that belongs to the user. This is what
`lcctl install` writes. It takes no package, no signature and no developer mode, only a folder that sandboxed processes
may read. LibreCodec then runs inside the app, in its sandbox and on its graphics device. Version 0.1.0 did not know
that. It used a package with the extension `windows.mediaCodec`, which only Windows in developer mode installs without a
signature, and which cannot contain a media source.

**One can be asked before Windows.** The same lists decide who is the first when there are several handlers for a type of
files. But a handler must also be registered as one, and for these types that is only possible in
`HKEY_CURRENT_USER\Software\Microsoft\Windows Media Foundation\ByteStreamHandlers`. Three details matter. The content type
counts before the extension, so `video/x-matroska` is needed as well as `.mkv`. Sandboxed processes may not read that key
until somebody allows it. And when a handler refuses, or cannot even be created any more, the next one is asked, so
nothing breaks after another user has removed LibreCodec.

**Every name counts once.** The list of the user replaces the one of the computer name by name. Where it names our
decoder, the one of Windows loses its approval, unless it has another name. So LibreCodec only takes the names of
formats Windows cannot decode, and gives whatever was there a second name that nobody asks for. The lists do not tell
video from sound either: RLE with 16 colours and Microsoft ADPCM share the identifier `{00000002-…}`.

**Long lists make every start slow.** Before a Store app plays anything, even a song that Windows decodes itself, Media
Foundation reads both lists from the beginning to the end, through `HKEY_CLASSES_ROOT`. That key shows two others as one,
and puts them together again for every single value. So twice as many names take four times as long: 700 names take three
seconds there, and a hundredth of one in the key of the user. Up to version 0.15.0, every extension, every content type
and every identifier of a format had a name, 1269 in all, and everything began five seconds late. But a component is
approved for all that it is registered for as soon as a single name leads to it. So `PreferDecoders` and `PreferSources`
write one name for each component, and others only where somebody else would be asked before it: about 80 in all.

**The enumeration has degrees of trust.** `MFTEnumEx` sorts decoders from the Store first when it is asked to sort.
With `MFT_ENUM_FLAG_SORTANDFILTER_APPROVED_ONLY` it applies the rules for Store apps in every process. The stricter
`MFT_ENUM_FLAG_SORTANDFILTER_WEB_ONLY`, for the content of web pages, still leaves our decoders out.

**WIC asks its own decoders first.** When the HEIF Image Extensions of Microsoft are installed, they open every HEIC and
AVIF file, whatever `ArbitrationPriority` or the patterns of other decoders say, and only accept approved decoders for
what is inside. That is why `lcctl install` puts ours on the list of the user. Without the extensions WIC uses our image
decoder. Removing them for good is not possible: Paint, for one, installs them again as soon as it opens such a picture.

**A decoder that says no can break the one of Windows.** WIC asks every decoder whose patterns fit whether it knows a
file, and then opens it with the same object. The decoders of Windows for DDS and PNG do not expect that, and answer
`WINCODEC_ERR_WRONGSTATE`. As long as they are the only ones that fit, they are not asked and everything works. So a
pattern that fits too much makes files fail that have always opened, although our decoder has done nothing but refuse
them. The one for TIFF can cope with it. We have tried our patterns with 36,000 icons, photos and pictures of other
programs, and none fits.

**The HEIF extensions want every photo in the right format.** They take the first one that a decoder offers, and decide
about colours and transparency themselves. The latter they ignore. In NV12 they use the matrix of BT.709 whenever the
primaries are those of BT.709 or sRGB, although most photos have the one of BT.601: a green of (30, 200, 31) becomes
(18, 174, 26). It does not matter what the decoder says about the colours. In P010 they get them right, but assume
something when the file does not say everything, and refuse photos without colour. So the first format depends on what
they tell about the photo. They are recognised by not giving a frame rate, which all sources of films do.

**WinUI does not draw while the screen is off.** Windows opened by a test are empty then, apart from their frame. It
looks exactly as if the registration had broken something.

**Negotiation decides, not decoding.** The pipeline tries the next decoder when one refuses a media type, but not when
decoding fails later. The H.264 decoder of Windows accepts every H.264 stream and then fails with 10-bit ones, so
nobody else gets a chance. The one for MPEG-2 from the Store does the same with 4:2:2.

**The media engine asks once.** `IMFMediaEngine`, which the media player of Windows 11 and many newer programs use, does
not even try the next decoder when the first one refuses. The one of Windows for Opus only knows mono and stereo, so
films with surround sound in Opus did not play at all in such programs, while the source reader found ours. That is why
ours comes first for Opus. For AAC it does not, although it is the same with more than six channels: too much depends on
that decoder, protected content above all. Files with such sound are rescued instead.

**The media engine changes types on the way.** When a source announces a new type in the middle of a stream, the media
engine gives it to the decoder and goes on, without selecting an output type again. So a decoder must not forget its
output type as long as it still fits. The AVI source does this whenever the palette of a video changes. It leaves out the
new colours, though, so the pictures would keep those from the beginning of the file. That is why ours takes such files.

**Requests come late, and early.** To jump to another place, the media engine stops the source and starts it again, and
some of its threads still ask for samples in between. The documentation wants `MF_E_INVALIDREQUEST` for that, but this
ends the playback. The sources of Windows answer that the stream has ended, which does no harm. Ours forgets such a
request, like those that were waiting when it was stopped. Others ask for the first sample of the new place as soon as
`Start()` has returned, long before the source has got there. If such a request is forgotten with the older ones, which
happens now and then, the player waits forever. So requests go through the same queue as all other calls.

**The end has to be told again.** Sources are far ahead of what is seen, so near the end of a film they have delivered
everything long before. After a pause the media engine wants to hear about the end once more. The sources of Windows
repeat `MEEndOfStream` and `MEEndOfPresentation` with every start, and without that the film never ends.

**The first picture is a signal.** The decoders of Windows ask for a new output type when they have seen the first
picture, even if the one before was right. `MediaPlayer`, the class for apps, relies on it. If nobody has given it a place
to show the film yet, because only the sound is of interest or the window comes later, it prepares its output at that
moment, and waits forever if it does not come. So ours do the same. They add `MF_MT_GEOMETRIC_APERTURE` to the type,
because the pipeline only passes it on when it is a different one.

**Players ask for fewer pictures in two ways.** A player can set a drop mode through `IMFQualityAdvise`. With
`IMFQualityAdvise2` it can also report how late a picture is. The decoder then [adjusts the request](#when-the-computer-is-too-slow)
in smaller steps. Players need not use either interface and can also drop pictures themselves.

**Subtitles need an end.** Pictures of Blu-ray Discs may have a duration of zero, and then stay until the next one comes.
But that only works if it comes at the last moment. When a source delivers several of them in advance, as sources do, the
older ones are never removed. Text with a duration of zero is never seen at all.

**Windows mixes up the colours of these pictures.** A colour is its luma, the difference to red and the one to blue.
Windows takes the last two for each other, and yellow becomes light blue. It also uses the matrix of SD television for
all of them, although Blu-ray Discs have the one for HD. That is the same in Matroska files, which Windows opens itself.
Ours get colours that are right after these mistakes.

**One picture can end all subtitles.** If it is as large as the screen it belongs to, Windows refuses it, and shows nothing
that comes after it. So `PictureConverter` leaves out the last row then.

**Windows knows half of ASS.** It understands `\an`, `\pos`, `\c`, `\N` and the margins, but shows `\{` and `\h` as they
are. It ignores outlines and shadows, and only draws the box of `BorderStyle=3`. And as soon as somebody has chosen a
style for captions in the settings, that one replaces all colours.

**The source reader waits for itself.** When a source has just ended and the program jumps back, `IMFSourceReader` now
and then waits for an event that has already been. This also happens with an MP4 file and nothing but components of
Windows. Players do not use it.

**A decoder that is only registered can take over.** Players look for a chain from the source to the loudspeakers, and
prefer one without a converter. Our decoders deliver floating point numbers, as the loudspeakers want them, so for FLAC
ours was chosen, although the one of Windows is in front of it. But the source of Windows for FLAC does not deliver
frames. It delivers pieces of 64 KiB, and only the decoder that comes with it knows. Version 0.1.0 played what it found
at the beginning of each piece. Since then our decoders are not registered for anything that the ones of Windows do
completely.

**Some decoders are from 1995.** G.711, GSM and the two kinds of ADPCM are decoded by codecs of the Audio Compression
Manager with a new coat. They only know the sampling rates of telephones and sound cards then: 8, 11.025, 22.05 and 44.1
kHz. A file with 16 or 48 kHz does not play at all. There ours come second.

**AAC can describe its own loudspeakers.** The header has numbers for the usual arrangements, and zero says that a
description follows. FFmpeg writes one for 5.1 channels from Dolby Digital, where two loudspeakers are at the side and
not at the back. The decoder of Windows accepts it, and is silent. Such files need to be rescued. The media type should
not say where the loudspeakers are either: with four channels, the decoder of Windows then refuses what it would play
otherwise.

**Times may be guesses.** WAV and AVI files have none for sound. The sources of Windows calculate them from the number
of bytes, with a rate from the header that is often a little wrong. A decoder that believes them inserts or drops
samples all the time, and that crackles. Ours follows them only where something is missing. It recognises such types by
the attributes that the others have and these do not: `MF_MT_ALL_SAMPLES_INDEPENDENT`, a sample description of MP4, or
the name in a Matroska file.

**AVI files know no times for pictures either.** They follow each other in the order in which they are decoded. That is
what the source of Windows takes for their time, although B-frames are shown before pictures that were decoded earlier.
The decoder of Windows for MPEG-4 puts that right. The one for H.264 does not, and the pictures jump back and forth.
FFmpeg notices the problem, but then takes the moment at which a picture leaves the decoder, which is one or two pictures
too late. `PictureTimes` hands the times out in the order in which the pictures are shown.

**A time can be passed on.** After a jump, some pictures cannot be decoded, because they need one that was skipped. The
MPEG-2 decoder of Windows leaves them out, but gives their time to the next picture without one. On DVDs that are most
of them, and the picture came too late to be seen. So `Demuxer` removes the times of what cannot be decoded.

**Sources only look at the beginning.** The one for broadcasts wants to see 256 KiB to find out what is in a stream. In
a shorter file it believes what is announced, and does not see DTS at all. In others it recognises MP3, Dolby Digital and
DTS by their content, but only looks at streams with certain types: `01` to `04`, `0f`, `11`, `1b`, `24`, `80` to `87`,
`a1`, `a2`, and three that are rare. Private data (`06`) is only looked at if there is one of the descriptors for
Dolby Digital. That is enough for European television. But TrueHD, and all else that comes with `80` or `83`, is taken for
PCM. The source for DVDs looks for pictures and sound in the first 3 MiB. When a file ends before it is certain, it gives
up, although it could play what is there. It refuses many clips of a second, and all that have no sound or no pictures.

**Sound on DVDs has a header of its own.** Four bytes come before each piece, and the source of Windows removes them for
Dolby Digital. For DTS it does not, and those between two halves of a frame spoil it: every second one was lost.
`PacketReader` recognises them.

**One box too many.** The description of Apple Lossless in an MP4 file is a box in a box. FFmpeg adds another one with the
bit rate, as the standard allows. Windows then does not see the sound. It also refuses QuickTime files with Dolby Digital
or DTS, although it knows both in MP4 files.

**VC-1 has one byte more.** Programs of Microsoft put it in front of the headers, and other programs follow them. Its
decoder refuses the headers without that byte. FFmpeg leaves it out, so films it has copied from a Blu-ray Disc into a
Matroska file do not play.

**Players do not look at the matrix.** The type of a picture says with which matrix its colours were made. But the video
processor and the renderer go by the primaries, and take the matrix that belongs to them. When these are not known, they
guess, and small pictures get the wrong one. So our decoders tell the primaries that belong to the matrix, unless the
film has wider ones. And if a film says nothing at all, Windows only looks at the height, and takes everything with 10
bits for HD. Then films in HD without their black bars and small ones with 10 bits, like many anime, have the wrong
colours. So our decoders say what is usual for the size, by the same rule as other players. `MediaPlayer` does not expect
the colours of older television with 10 bits before build 26100, and fails as long as nobody has given it a place for the
pictures. There, such films are offered with 8 bits first.

**Old QuickTime files count bytes.** Their first version describes compressed sound as if it was not compressed, one
sample at a time. The source of Windows takes that literally and delivers IMA ADPCM byte by byte.

**PCM in Matroska files is described wrongly.** The source of Windows counts only one channel in the bytes per second. The
audio renderer refuses that, and nobody else has a decoder for PCM. Ours accepts it if this number is wrong, and
only then: it must not get in the way of all other sound that is not compressed.

**Thumbnails are made by a process that stays.** Explorer starts a `dllhost.exe` for that, and keeps it as long as any
folder is open, which can be for days. After an update it would go on with the old library, so `lcctl` ends it, together
with the one that reads [properties](#file-properties). Explorer starts them again when it needs them.

**Some property handlers cannot be replaced.** The one for Matroska and WebM only knows how long a film takes and what it
is called, but not how large its pictures are. We could say more. But apart from the documented list, `PropertyHandlers`,
there is another one for 56 extensions, `SystemPropertyHandlers`. That one counts, and it is protected even from
administrators.

**Web browsers have rules of their own.** Chrome decodes HEVC with the graphics card, and asks nobody. Edge looks for the
extension from the Store. It finds our decoder, but never loads it. Firefox takes the first decoder Windows knows, if it
can use the graphics card, and there are three obstacles on the way. Before it hands over its Direct3D 11 device, it asks
for `MF_SA_D3D_AWARE`, which is about Direct3D 9. We say yes, and refuse the devices of the old programs that mean it.
They go on with pictures in system memory, as before. It wants textures with `D3D11_BIND_DECODER`, which graphics cards
refuse together with what we need to fill them. That wish is ignored. And if it is offered P010 before the first picture,
it asks the graphics card for a decoder with 8 bits and textures with 10. There is no such thing, so it gives up, but
after the first picture it does not ask any more. So `VideoTransform` admits that it does not know the depth yet when
nobody has said anything about the film, which only happens with browsers.

**Small numbers mean Direct3D.** If the first part of a video subtype is a small number, the media engine takes it for one
of the `D3DFMT_…` constants, whatever the rest says. The private identifiers of version 0.1.0 were numbered like the
decoders of FFmpeg. There Sorenson Spark is 21, like `D3DFMT_A8R8G8B8`, and it did not play.

**Some decoders of Windows are wrong, not missing.** The one for MPEG-4 leaves most pictures black when FFmpeg has
encoded them with B-frames: two of three, if there are two between the others. With files from Xvid it has no problem.
So ours comes first. The one for H.263 also accepts H.263+, and never delivers a picture of it. The one for Motion JPEG
uses only every second block of the colours when a picture has 4:2:2 and the program wants NV12. The one for Apple
Lossless leaves surround sound in the order of the file, so that the centre comes out of the left speaker. In MP4 files
ours takes its place: Apple Lossless has a second name there, which the source offers first and the decoder of Windows
does not know. The source delivers the header without the box around it, which FFmpeg wants.

**The renderer has extensions.** Microsoft shows Dolby Vision with an extension from the Store that is not part of the
decoder but of the renderer. For MP4 files the source of Windows says which one is needed, in
`MF_MT_VIDEO_RENDERER_EXTENSION_PROFILE`: `dvhe.05` stands for profile 5. It also asks the decoder to pass the
instructions on, in `MF_MT_FORWARD_CUSTOM_NALU`. Ours does not, because its pictures need no more of them. But the name
of the profile is useful: with it, the decoder announces HDR10 from the beginning. In other files, it finds out with the
first picture. We have not tried it on a computer that has this extension.

**A surprise costs a picture.** Matroska files do not say in advance that VP9 or AV1 has 10 bits. The decoder finds out with
the first picture and changes its type. If the program wants NV12, the source reader then puts a converter behind the
decoder, and on an NVIDIA graphics card the first picture out of it is whatever was in the memory before. Our own media
source tells the decoder what to expect.

## Safety

The library parses files from anywhere inside the processes of others. Therefore:

- FFmpeg is configured from a list of what we need. Encoders, muxers, filters, protocols and network code do not
  exist in the library. Only the control tool makes a connection, for [updates](#updates).
- Because of the rescue, the headers of MP4, Matroska, AVI, WAV and Windows Media files and the beginning of broadcasts,
  AAC and FLAC are read in every program that opens them with Media Foundation. FFmpeg's code for that is tested continuously by
  [OSS-Fuzz](https://google.github.io/oss-fuzz/).
- FFmpeg is newer than its last release: `ports/ffmpeg-decoders` adds what its developers have corrected since then for
  damaged files. Little CMS is newer than in vcpkg for the same reason.
- Everything was tried with AddressSanitizer before version 0.9.0, also in FFmpeg, dav1d, `libjxl` and Little CMS: with
  the tests, with the 1682 films and sounds from the collection FFmpeg is tested with, with 321 recordings of broadcasts,
  camcorders and DVDs, and with 16 314 damaged copies of them, while jumping around. It found one mistake in FFmpeg,
  which our port corrects.
- The decoders for still pictures are more exposed than others: Explorer opens such files as soon as somebody looks into
  a folder. They were tried with almost 90 000 damaged files in the same way, and Little CMS 2.20 with another 118 000
  whose colour profile was damaged.
- What came with version 0.15.0 was tried again, first FFmpeg alone, then our code, then both together: films, sounds
  and music with some 270 000 damaged files, [drawings](#drawings) with 785 000. This has found two mistakes in FFmpeg,
  with which a damaged file could end the whole program, and others in the libraries for drawings and for the music of
  consoles. The newest version of the latter had just corrected most of them. That is why the ports of these libraries
  are our own.
- dav2d is young, so AV2 got the same treatment in version 0.16.0: 68 000 damaged streams and files, some of which were
  put together from several. Nothing was found.
- So did the readers for medical devices, GIMP, Krita and the textures of games, with 320 000 damaged files, the one for
  [previews of other programs](#previews-of-other-programs) with 300 000, and the
  words of karaoke files with 10 000. The drawings of Illustrator are read by a component of Windows, which gets its
  corrections from Microsoft.
- Documents of Office, old and new, those of Visio and pictures recorded by Windows were tried with 25 000 damaged
  files. In archives, only the texts were damaged, because nobody would get any farther otherwise. Printed files and the
  recorded pictures themselves are drawn by components of Windows.
- Everything that Explorer draws was tried once more before version 0.16.0 was finished: 4489 files of 230 kinds and
  1872 pictures that others have put on the web, and 210 000 damaged copies of them. In many of these, numbers were
  replaced by some that are none, infinite, or far too large. With eight mistakes that this has found, such a file could
  end the process in which Explorer lets thumbnails be made, or keep it busy forever.
- Every comparison with something that is no number is false. `std::clamp()` leaves it as it is, and a whole number made
  of it can be anything. So what comes from a file only becomes a place in a list or a count after somebody has asked
  whether it is above the least one, as `CountOf()` in [`step_geometry.h`](../src/image/step_geometry.h) does. What is
  nowhere is left out before anything is drawn.
- The tags and covers of films and music were tried as well, since Explorer shows them. They are read in
  [processes of their own](#file-properties), and there were 64 000 damaged files.
- Everything is compiled with Control Flow Guard and marked as compatible with shadow stacks. Imported libraries are
  only loaded from `System32`.
- Exceptions never leave a COM method. Damaged data leads to missing frames or an error, not to the end of the
  process. The tests check that with systematically damaged files.
- Some functions of the C runtime do not return an error when they get something impossible, such as a date in the 14th
  month. They end the process. The runtime is a part of `librecodecs.dll`, so `DllMain()` can tell it not to do that, and
  nobody else notices.
- Nothing is printed and no files are written. Messages go to Event Tracing for Windows, see
  [Troubleshooting](troubleshooting.md).

## Dependencies

FFmpeg, dav1d, dav2d, libjxl, Little CMS, bcdec, libarchive, ufbx, Draco, meshoptimizer, Zstandard and the libraries for
music and drawings are linked statically, with the static C runtime. A program that brings its own FFmpeg does not
notice, and there is nothing to go missing. The versions are pinned by the baseline in `vcpkg-configuration.json` and by our own `ports`.
