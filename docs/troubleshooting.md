# Troubleshooting

## Who decodes what?

```powershell
lcctl status
```

shows where LibreCodec is installed, whether Store apps can use it, and which decoder Windows chooses for each format.

```powershell
lcctl probe "C:\Videos\clip.mkv"
```

asks Media Foundation to open a file and decode each stream, and reports how long that takes. A successful test does
not mean a player has started. Close and reopen the player after installation. Check for a prompt: Windows Media
Player Legacy can wait for confirmation because it does not recognise the file extension, even if Windows can decode
the sound. Other players may use their own decoders or a different source for the same file.

## Typical cases

**Windows does not start `install.cmd` or `lcctl.exe`.** They are not signed. In the dialog *Windows protected your PC*,
the button *Run anyway* appears after a click on *More info*. *Smart App Control* offers no such button: LibreCodec only
works where it is off.

**An antivirus program deletes the archive, or something in it.** It is guessing, because every new version is a program
that nobody has seen before. [This page](code-signing.md#antivirus-programs) tells how to make sure that the file is
genuine, and what helps.

**A program does not notice LibreCodec.** Close it completely and start it again. Some programs, like Chrome and VLC,
bring their own decoders and never ask Windows.

**A web page does not play a film in HEVC.** *Firefox* needs LibreCodec, a restart, and a graphics card that can decode
HEVC, because it does not accept anything slower. The page `about:support` shows what it has found under *Codec Support
Information*. It does not decode more than eight films at once, and does not open Dolby Vision profile 5. *Chrome* and
*Opera* only need the graphics card. *Edge* wants the *HEVC Video Extensions* from the Store: without them, `edge://gpu`
says *HEVC installed: true*, because it has found LibreCodec, but also *HEVC version: Not Installed*.

**It works everywhere but in the media player of Windows 11 or other Store apps.** `lcctl status` says what is missing.
Store apps need an installation for all users, with `install.cmd` or `lcctl install --all-users`. Other users of the
computer have to log on again after that. If this does not help, they can run `lcctl install` themselves, in
`C:\Program Files\LibreCodecs`.

**LibreCodec does not update itself.** `lcctl status` says whether it should, and what went wrong the last time. With a
connection that has a data limit, it waits. `lcctl update` tries it at once. Behind some company networks, Windows itself
cannot reach GitHub although the users can; then `lcctl update` works, and the automatic updates do not.

**`.flac` files end too soon, or have gaps.** That was a defect of version 0.1.0. Install the current one.

**The player shows no subtitles.** They are off until somebody chooses them in the player. If it offers none, there may
be none in the file: in many films they are part of the pictures or in a separate file. In recordings from television
they are only there if the receiver has kept them, and many leave teletext out unless they are told otherwise. Not every
program can show the ones inside of a file. The media player of Windows 11 can.

**Teletext does not have its colours.** Whoever has chosen a style in *Settings > Accessibility > Captions* sees all text
in that one, also if it is the one called *Default*. Colours, which tell who is speaking, are only shown as long as
nobody has done that. To go back, delete the key
`HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\ClosedCaptioning` with the registry editor, and restart the
player. Subtitles that are pictures always look as they were made.

**A film looks purple and green.** It is probably one in Dolby Vision profile 5. LibreCodec shows these in the right
colours since version 0.4.0. If the *HEVC Video Extensions* from the Store are installed, those decode the film. Then it
also needs the *Dolby Vision Extensions*, or you uninstall the former in *Settings > Apps*. Explorer keeps thumbnails it
has made before; *Disk Cleanup* removes them.

**An `.ogv` or `.ogg` file does not play, and `lcctl probe` ends with 0xC00DA7FC.** The *Web Media Extensions* of
Microsoft open Ogg files before LibreCodec is asked, and fail with a few of them. Uninstall them in *Settings > Apps*;
then LibreCodec opens these files.

**HEIC pictures do not open.** `lcctl status` says that they are blocked by the HEIF Image Extensions of Microsoft. Run
`lcctl install` as the user who has the problem. That also works if LibreCodec is installed for all users.

**A Photoshop file is white, with a note.** Whoever saved it has switched *Maximize Compatibility* off. Then only
Photoshop can put the layers together. The thumbnail in Explorer comes from a small preview in the file.

**An Illustrator file only shows a text about PDF content.** Whoever saved it has switched *Create PDF Compatible File*
off. Then only Illustrator knows what is in it. Files of version 8 and older do not open at all.

**A raw photo takes a second to open, or is not sharp.** Some cameras only put a small finished photo into the file.
Then LibreCodec makes a large one of what the sensor has seen. If the result does not look like the small one, or when
there was hardly any light, the small one is shown in the size of the large one. Whoever wants to get more out of such a
photo needs a program for that, or the free *Raw Image Extension* from the Microsoft Store. Programs use it as soon as
it is installed.

**A file opens in a program that cannot show it.** Windows remembers what somebody has chosen for a file type, or used
last. With a right click, *Open with > Choose another app* also offers the media player of Windows 11 for the films and
the music that had no program before, and *Windows Photo Viewer* for the pictures. *Always* keeps the choice.

**Windows asks for a program when somebody opens a film.** Either there are several, and it wants to know which one, or
LibreCodec has not been set up for this user yet: log on again, or run `lcctl install` in
`C:\Program Files\LibreCodecs`. The latter is also the reason when the media player does not play the file.

**Explorer does not show how large the pictures of an `.mkv` file are.** Windows reads the properties of Matroska and WebM
files itself, and only knows their length and their title. It protects that from other programs. `lcctl probe` tells more
about any file, and so do the properties of films in most other formats.

**Explorer shows no thumbnail for a file it tried before.** It remembers failures. Clear the thumbnails with *Disk
Cleanup*, or rename the file.

**A PDF document has no thumbnail.** Those with a password never have one, and neither have those with more than 256 MB.
If Adobe Acrobat is installed, it decides: *Edit > Preferences > General > Enable PDF thumbnail previews in Windows
Explorer*.

**Playback stutters.** Compare `lcctl probe` with and without `--cpu`. If both take the same time and the frames are
*delivered in system memory*, the graphics card is not used. The list at the end of `lcctl status` shows what it
supports; a new driver may help. Films of cameras in 4K often have 4:2:2 and need a card that knows it. The processors of
Intel contain one since the 11th generation, unless their name ends with *F*. If it is not in the list, it is switched
off, as in many computers that have another card. The setting for it in the firmware is often called *iGPU Multi-Monitor*
or *Internal Graphics*.

**A film looks less smooth when the computer is busy.** If the player reports a delay, LibreCodec can ask the decoder
[to skip some pictures](architecture.md#when-the-computer-is-too-slow). In a [trace](#recording-a-trace), *the player is
late* indicates a request, not how many pictures were actually skipped. The player itself may also skip pictures.
Check whether the graphics card can decode this format as described above, or try playing the film under a lighter load.

**Something is wrong and it might be LibreCodec.** `lcctl uninstall` removes everything it has added.

### Opus surround in Ogg

**Movies & TV or Groove Music shows 0x80070057 for an `.opus` or `.ogg` file, but stereo works.** On Windows 10
22H2 with Web Media Extensions 1.0.20875.0, `lcctl probe` reports six channels, `no decoder: 0xC00D36B4` and a
missing `OpusHead` channel map. The header can be in the file even when the Ogg source does not give it to the
decoder. We did not see this problem on Windows 11 with Web Media Extensions 1.0.62931.0.

Keep the original. With [FFmpeg](https://ffmpeg.org/), copy the first audio track into a **new** Matroska file:

```powershell
ffmpeg -n -i "recording.opus" -map 0:a:0 -c:a copy "recording.mka"
lcctl probe "recording.mka"
```

This copies the compressed sound without re-encoding it. It does not copy other tracks or video. Renaming the
original does not change the container. Test playback in the player as well as checking for six channels and the
duration of the sound in the probe.

## Recording a trace

LibreCodec reports what it does to Event Tracing for Windows. In a command prompt that runs as administrator:

```bat
logman start LibreCodecs -p {01029A73-A491-414E-981E-FF53586D6282} 0xffffffffffffffff 5 -ets -o trace.etl
rem ... now open the file ...
logman stop LibreCodecs -ets
tracerpt trace.etl -o trace.xml -of XML
```

`trace.xml` then contains messages such as which decoder was opened, whether the graphics card is used, and
complaints of FFmpeg about the data. *opened a ... file* means that LibreCodec has opened the file itself; otherwise
Windows has. File names do not appear in it, except for their last part when a file has an unknown format.
