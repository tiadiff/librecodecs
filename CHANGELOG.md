# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com), the versions
[Semantic Versioning](https://semver.org).

## [0.16.0] - 2026-12-31

### Raw photos of cameras and phones

- **Raw photos can open in Photos and other programs and have thumbnails in Explorer**: those of Canon (`.cr2`, `.cr3`,
  `.crw`), Nikon (`.nef`, `.nrw`), Sony (`.arw`, `.sr2`, `.srf`), Fujifilm (`.raf`), Panasonic and Leica (`.rw2`,
  `.rwl`), Olympus and OM System (`.orf`), Pentax (`.pef`), Samsung (`.srw`), GoPro (`.gpr`), Sigma (`.x3f`), Minolta
  (`.mrw`), and the professional ones of Hasselblad, Leaf and Mamiya. Windows 11 leaves all of them to an extension from
  the Store, which many computers do not have.
- **This includes ProRAW photos from newer iPhones and many `.dng` files that Windows refuses.** It knows version 1.4 of
  this format. iPhones have asked for version 1.7 since they store such photos as JPEG XL, and so do the programs of
  Adobe.
- What is shown is the finished photo that the camera has put into the file, upright and in the right colours. That is
  as fast as with a JPEG file. Explorer also tells when a photo was taken, and with which camera.
- **If that one is small, you still see every pixel.** Panasonic and many cameras of Sony only store 2 megapixels, and
  Hasselblad, Leaf and Minolta even less. LibreCodec then makes a photo of what the sensor has seen, in about a second.
  **It looks like the one of the camera**, because both are compared: how bright everything becomes, which colours the
  maker likes, what was white, and how lines that the lens has bent and dark corners are corrected. Colours can still
  differ, especially with DNG files. Grain of photos that were taken in the dark becomes less.
- **GoPros, many Android phones, and some apps for iPhones only store what the sensor has seen.** These photos are
  developed the way the file says. So are those with 48 megapixels of an iPhone, because the finished photo in such a
  file only has 12.
- If a raw file contains a tiny white JPEG in place of the preview, Explorer can use the larger thumbnail from its
  Exif directory. This does not replace the full-size photo or recover missing sensor data.
- The decoder reports upright pixels in the EXIF information of rotated TIFF-based photos. Different versions of
  Photos can still show different results. With Microsoft's Raw Image Extension, some CRW and NEF files open in
  Photos but have no thumbnail in Explorer.
- Of 272 raw photos from about 190 cameras and phones, taken between 1996 and 2025, 259 open. The others are not
  complete, were made with unofficial software for the camera, or come from the first two cameras of Sigma.
- **Some that Windows opens itself are no longer small.** Of the `.dng` files of many cameras and drones, Windows 11
  takes a preview. That has 960 by 720 pixels with a drone by DJI, and even less with a Leica T or a Ricoh GR. Now all
  12 or 16 megapixels are there.
- Where Microsoft's *Raw Image Extension* is installed, programs go on using that one for what it knows.

### Drawings, paintings and other pictures

All of these have thumbnails in Explorer now, and a double click shows them in *Windows Photo Viewer* if no other
program is responsible for them.

- **Drawings of Adobe Illustrator** (`.ai`), so nobody has to ask for a logo again because it does not open. White ones
  get a dark background, on which they can be seen. All 69 files that we have found on the web open, made with versions
  from CS4 to 2024.
- **GIMP** (`.xcf`), **Krita** (`.kra`) and **OpenRaster** (`.ora`). GIMP does not store the finished picture, so
  LibreCodec puts the layers together, with groups, masks and all of its ways to mix colours. Only the filters of GIMP 3
  are left out.
- **Pictures of medical devices** (`.dcm`): what hospitals and dentists give their patients on a disc, from X-rays to
  ultrasound, in every kind of compression that is in use. If there are several, the one in the middle is shown. This is
  for looking at them, not for a diagnosis: a screen shows fewer shades of grey than the files have.
- **Textures of games** (`.dds`). Windows opens three kinds of them, and now all others open as well, up to the newest
  ones, those with high dynamic range, and cubes, which are unfolded.
- **Drawings that Windows itself has recorded** (`.wmf`, `.emf`, `.wmz`, `.emz`), like the clip art of old collections
  and the diagrams of many programs. Windows 11 shows the same icon for all of them. They are sharp in every size.
- **Photos under names that Windows does not know**: those for two eyes (`.mpo`, `.jps`) and of Insta360 (`.insp`), the
  small ones that cameras put beside a film (`.thm`), and what browsers make of a name, like `.jif` and `.jpg_large`.
  Pictures that have got the wrong name on their way, like a JPEG that is called `.heic`, have a thumbnail as well.
- **Films of DJI**: the small versions of the newer drones and cameras (`.lrf`) and those for all directions (`.osv`).

### Explorer shows what is in documents and in the files of other programs

**PDF documents look like their first page.** Windows 11 shows the same icon for all of them, unless some program for
documents changes that, and Edge does not.

**So do documents of Word, Excel and PowerPoint, on computers without Office as well** (`.docx`, `.xlsx`, `.xlsb`,
`.pptx`): with their fonts, colours, pictures, tables and diagrams. Those of Office 97 to 2003 (`.doc`, `.xls`, `.ppt`)
and texts in the Rich Text Format (`.rtf`) are shown, too. If Office is installed, Explorer only shows documents into
which somebody has asked to store a picture. Hardly anybody does that, so there is more to see on these computers as
well. Of 1372 documents that others have put on the web, 1296 are shown, and most of the others have a password or are
damaged. They look nearly the same as in the programs of Microsoft: this was compared with PDF files that those have
made of the same documents, and with the small pictures of PowerPoint.

**Those of LibreOffice and OpenOffice are sharp in every size** (`.odt`, `.ods`, `.odp`, `.odg`). They have a picture of
their first page in them, but Explorer only shows it if one of these programs is installed, it is small, and other
programs that write the same formats leave it out. Now LibreCodec draws the page itself, with its tables, diagrams and
shapes, and it looks nearly the same. Of 404 documents from the web, 387 are shown, and the others have a password or
are damaged. Files of OpenOffice.org 1 (`.sxw`, `.sxc`, `.sxi`) and those that are a single text (`.fodt`) are there as
well.

**What else is in offices is there without its program**: drawings of Visio (`.vsdx`, `.vsd`), everything that somebody
has printed into a file (`.xps`, `.oxps`), documents of WPS Office (`.wps`, `.et`, `.dps`) and of Hancom Office from
Korea (`.hwp`, `.hwpx`), and the plans and models that Autodesk makes for others (`.dwf`, `.dwfx`).

**What comes in the mail can be seen without opening it:**

- **Letters that somebody has stored as a file** (`.eml`, and `.msg` of Outlook): who has written them, to whom and
  when, the text with its colours, tables and pictures, and the names of the files that came with them. Pictures on
  websites are never fetched, because that tells the sender that somebody has looked at the letter.
- **Electronic invoices** (`.xml`) are written for computers, and people only see brackets. Now they look like an
  invoice, with the seller, the customer, every position, the taxes and the sum: those of Italy (*FatturaPA*), and those
  of all of Europe in both of its formats (*UBL*, which Peppol uses, and *CII*, which is in ZUGFeRD and Factur-X). 149
  of 150 real ones and examples of authorities are shown. For all other `.xml` files, nothing changes.
- **What was signed** (`.p7m`), as authorities, lawyers and banks in Italy send it: one sees what is inside, for example
  the first page of the contract, also if several people have signed. Whether a signature is right is another question,
  and a thumbnail has no answer to it.
- **Contacts and dates** (`.vcf`, `.ics`) become a business card, with the photo or the first letters of the name, and
  the sheet of a calendar, with what happens on that day. If there are several in a file, they are a list.
- **Websites that somebody has kept** in a single file (`.mht`, `.mhtml`) look like a page, with the pictures that are
  in the file.

**Scanned books and old magazines look like their first page** (`.djvu`, `.djv`). Libraries and archives have stored
millions of them in this format, for which Windows has no program at all. All pages open that are complete in one file.

**Notes and calculations of programmers are written on paper** (`.md`, `.ipynb`): titles, lists, tables, code in
colours, and the pictures that Python has drawn. Those on websites are not fetched.

**What somebody has drawn to explain something can be seen:** the diagrams of diagrams.net, which was called draw.io
before (`.drawio`), sketches of Excalidraw (`.excalidraw`), how work goes on in a company (`.bpmn`), graphs of yEd
(`.graphml`), and maps of thoughts (`.xmind`, `.mm`, `.mmap`, `.opml`). Of 731 diagrams from the web, 690 are shown, and
there is nothing to draw in the others. Only the pictures from the libraries of these programs are missing, because they
are not in the files.

**Parts and machines that were constructed with any program are shown without it**, if they are in the format STEP
(`.step`, `.stp`), which all of these programs exchange: with their colours, and every part in its place. Of 303 files
from SolidWorks, Inventor, Fusion, Creo, NX, Solid Edge, Onshape, FreeCAD, KiCad and others, 302 are shown, and the last
one only has lines. A circuit board with all of its parts, whose file has 57 megabytes, takes two seconds. The older
format IGES (`.igs`, `.iges`), which suppliers still use, is shown as well.

**So are drawings in the format DXF** (`.dxf`), which every program for drawings knows, and with which laser cutters and
milling machines work: on white paper, in their colours, with dimensions, areas and the parts that are used several
times. Of 265 files from 35 years, 262 open. Those that AutoCAD has written without a text open, too.

**Buildings stand there as they were planned** (`.ifc`, `.ifczip`), with walls, windows, roofs, pipes and furniture in
their colours: this is the format in which architects, engineers and authorities all over the world exchange them, from
Revit, ArchiCAD, Allplan and others. Windows and doors are cut out of the walls, a valley around a house is only seen
close to it, and marks for surveyors are left out. All 109 files from the web are shown that have something to see in
them. A school, whose file has 57 megabytes, takes two seconds. Until now, one had to start one of these large programs
for that.

**Circuit boards look as if they had just been made**, green and with golden contacts, and circuits as on paper: those
of KiCad (`.kicad_pcb`, `.kicad_sch`) and of EAGLE (`.brd`, `.sch`), and what factories get, for every layer and for the
holes (`.gtl`, `.gbr`, `.drl` and others). Of 2021 files, 1931 are shown, and nearly all others are empty.

**Embroidery looks as if it was finished**, with threads that shine and in their colours: the files of Brother (`.pes`),
Tajima (`.dst`), Janome (`.jef`, `.sew`), Husqvarna Viking and Pfaff (`.vp3`, `.hus`, `.vip`), Melco and Bernina
(`.exp`), Singer (`.xxx`), and of the large machines in factories. Windows shows the same white sheet for all of them.
Of 1876 files in 17 formats, 1846 are shown, and there is hardly a stitch in the others. Some only say when another
thread comes, but not which one. These get colours that are easy to tell apart.

**What a 3D printer makes is shown even if the slicer has left out the picture** (`.gcode`): the finished print, in the
colours of the filaments, with grey supports, and without the line around it. If there is a picture, it is shown as
before, now also with the packed files of Prusa's newer printers (`.bgcode`), those for UltiMaker and MakerBot, and
those for printers with resin (`.ctb`, `.photon`, `.pwmx`, `.goo`, `.sl1` and others).

**So is what a mill, a laser, a lathe or a plotter does** (`.nc`, `.ngc`, `.tap`, `.cnc`, `.plt`, `.hpgl`): lines on
paper, which are the darker the deeper they go. A photo for a laser looks like that photo. The jobs of most lasers from
China (`.rd`) are drawn in the same way, and projects of LightBurn (`.lbrn2`), xTool (`.xcs`), VCarve (`.crv`) and of
cutters by Silhouette and Brother (`.studio3`, `.fcm`) have their picture. Of 144 files for plotters from instruments
and programs for construction, 142 are shown.

**Ways that somebody has gone are drawn as on a map**, with a green dot where they begin: those of watches, phones, and
programs for maps (`.gpx`, `.kml`, `.kmz`, `.tcx`, `.fit`), and flights of gliders (`.igc`).

**So are borders, roads and places** (`.geojson`, `.topojson`, `.shp`): neighbours have different colours, and large
maps have a sea. Authorities give away the whole world in these formats, but nobody could see which file is which
country. Of 205 maps, 199 are shown, and the others are empty or damaged.

**Molecules turn their best side to you.** Flat ones (`.mol`, `.sdf`, `.mol2`) are drawn as in a book, with letters only
for what is not carbon. Others have balls and sticks, proteins and DNA from the Protein Data Bank (`.pdb`, `.cif`) are
ribbons in the colours of the rainbow, and salts, metals and stones (`.cif`) fill one cell of their crystal.
Large ball-and-stick models need less memory, especially when a 32-bit program asks for many thumbnails in a row.

**Models look like what they are**: those for 3D printers (`.stl`, `.3mf`), those of scanners (`.ply`), and those for
the screen (`.obj`, `.glb`, `.fbx`), which many websites give away and most programs for models exchange. They are seen
from the front, from the right and from above, with their colours, the pictures on their surfaces, and what is behind
glass. Of 271 models from the collections of three projects for such programs, all are shown that have something in
them, except for two whose parts are in other files. Every fifth `.glb` file from the web is packed, with Draco or
meshoptimizer, and these are shown as well. Another collection has models for games in every version of their format,
and all 656 that have a surface are shown. One with 5 million triangles takes less than a second. Windows itself only
shows `.3mf` files into which somebody has put a picture. Figures for virtual worlds (`.vrm`) look at whoever sees them,
and have let their arms down. **What iPhones show in a room is there, too** (`.usdz`): things that somebody has scanned,
and furniture from the websites of shops, as well as the formats of Pixar that are in these files (`.usdc`, `.usda`).
Figures stand as their film begins. Older formats are there as well, from 3D Studio (`.3ds`), COLLADA (`.dae`) and the
first models for the web (`.wrl`, `.x3d`) to those of MagicaVoxel (`.vox`), which consist of cubes, `.amf` and `.off`.

**Scans that look like a photo from every side look like one in Explorer.** Apps for phones make them from a film of
something, and they are known as Gaussian splats (`.splat`, `.spz`, `.ksplat`, `.sog`, and many `.ply` files). Until
now, one had to open a website to see what is in such a file. The street around a thing that was scanned is left out.
Laser scanners, drones and cars only see points (`.las`, `.pcd`, `.pts`, `.xyz`). These become hills, trees and houses.

**Figures for games keep their sharp pixels** (`.aseprite`), and fonts for websites show their letters (`.woff`,
`.woff2`), as Windows does with others.

**Apps for phones show their icon** (`.apk`, `.xapk`, `.apkm`, `.apks`, and `.ipa` for iPhones), as a phone puts it
together and rounds it. So do programs from the Microsoft Store (`.msix`, `.appx` and bundles of them), extensions for
browsers and for Visual Studio Code (`.crx`, `.xpi`, `.vsix`), what programmers use in their programs (`.nupkg`),
programs for a Mac (`.icns`), games for the Nintendo DS (`.nds`), and everything for Minecraft: mods, packs and worlds
(`.jar`, `.mcpack`, `.mcaddon`, `.mcworld`). **Whoever makes games** sees what is in packages for Unity
(`.unitypackage`), and the things of the Unreal Engine that have a picture (`.uasset`), without starting one of these
large programs. **Games that children make with Scratch** (`.sb3`, `.sb2`) show the stage as they begin, with everybody
at their place, and so does what teachers draw with GeoGebra (`.ggb`).

**What somebody has built in Minecraft stands there** (`.litematic`, `.schem`, `.schematic`, `.nbt`, `.mcstructure`):
houses, castles and machines, block by block, instead of the same sheet for all of them. Models that were made for it in
Blockbench (`.bbmodel`) have their pictures on them, with sharp pixels.

**Other things for games and consoles have a picture as well:** textures of Half-Life, Warcraft and Arma (`.vtf`,
`.blp`, `.paa`), and programs for the PlayStation Portable and Vita, the Nintendo 3DS and Switch (`.pbp`, `.vpk`,
`.cia`, `.3dsx`, `.nro`).

**Brushes, patterns and colours can be told apart** without the program for painting: those of Photoshop (`.abr`,
`.pat`, `.aco`, `.act`), GIMP (`.gbr`, `.gih`, `.gpl`), Procreate (`.brush`, `.brushset`, `.swatches`) and Krita
(`.kpp`).

**Many programs put a small picture of what is inside into their files. But Explorer only shows it on computers that
have the program**, and everybody else sees white sheets. Now it does so for more than 70 kinds of files:

- **Construction and models:** AutoCAD (`.dwg`), SolidWorks (`.sldprt`, `.sldasm`), Inventor (`.ipt`, `.iam`), CATIA
  (`.CATPart`, `.CATProduct`, `.CATDrawing`), NX (`.prt`), Creo (`.prt`, `.asm`), Solid Edge (`.par`, `.psm`, `.asm`,
  `.dft`), Fusion (`.f3d`), Revit (`.rvt`), Rhino (`.3dm`), SketchUp (`.skp`), 3ds Max (`.max`), Blender (`.blend`),
  FreeCAD (`.FCStd`), and the instructions for 3D printers (`.gcode`).
- **Design and painting:** CorelDRAW (`.cdr`), InDesign (`.indd`), PostScript (`.eps`), Affinity, Sketch, Adobe XD,
  Procreate, Clip Studio Paint, paint.net and PaintShop Pro.
- **Books and comics:** the covers of `.epub`, `.fb2`, and of books for the Kindle (`.mobi`, `.azw3`), and the first
  page of comics, whichever program has packed them (`.cbz`, `.cbr`, `.cb7`).
- **Documents:** what comes from a Mac (`.pages`, `.numbers`, `.key`), Publisher, and music from MuseScore.

Nothing else changes for these files: a double click opens the same program as before. Where the program itself makes
such pictures, they stay. Some files have none, because it can be switched off, and in FreeCAD it has to be switched on.

### Films in AV2

- **Films in AV2, the successor of AV1, play in the media player of Windows 11**: in `.mp4`, `.mkv`, `.webm` and `.ivf`
  files, and without a container (`.obu`, `.av2`). The format was finished this year, and the first programs that make
  such films have just come out. They have thumbnails and a length in Explorer, like all others.
- The pictures are the right ones to the last bit, and each comes at the right time. That is not a matter of course:
  half of them are not in the file one after the other, but come together with others and wait for their turn. This was
  tried with 88 films of the Alliance for Open Media, with 75 from the developers of the decoder, and with new ones.
- Films for two eyes show what the left one sees.
- No graphics card decodes AV2 yet. A processor from the last years manages Full HD, but with 10 bits not much more than
  30 pictures per second. The decoder, [dav2d](https://code.videolan.org/videolan/dav2d), is becoming faster from month
  to month.

### Music from MIDI files

- **MIDI files play in the media player of Windows 11** (`.mid`, `.midi`, `.rmi`), with the instruments that every
  Windows has. That player does not open them by itself, and the old one that does is not on new computers any more.
- **Karaoke files** (`.kar`), and all other MIDI files with words, become a karaoke film. The words are on the screen in
  large letters and turn yellow while they are sung, as long as the notes of the singer. The next lines are below, three
  dots count down the seconds before a verse, and the title is there while nobody sings.
- Everything else works as with other music. It is possible to jump to any place at once, and Explorer shows the title,
  the artist and the length.
- They sound like in the old player of Windows, only better: high tones are clear, nothing is distorted when many
  instruments play at the same time, and all of them are in the same room.
- Many of these files are thirty years old and have been damaged on their way through the network. LibreCodec plays what
  is left of them. Of 17,256 songs from a [public collection](https://colinraffel.com/projects/lmd/), seven do not play,
  and those are no MIDI files.

### Voices from phones

- **Recordings in the better format of phones play** (`.amr`). There are two kinds of these files. Windows only knows
  the older one, but accepts both, and then fails at once. Of the real ones that we have found on the web, one in eight
  was of the newer kind.
- Sound from websites (`.weba`) opens with a double click.

### Diagnosing sound problems

- If a Windows media source omits the channel map for Opus surround and no decoder accepts it, `lcctl probe` now
  explains what is missing. This is a diagnostic, not a change to the Windows Ogg source. With older Web Media
  Extensions on Windows 10, the same audio plays when copied to Matroska without re-encoding.

### Fixed

- **Films and music start at once in the media player**, and in all other apps from the Store. Each of them began about
  five seconds late, even an MP3 file that Windows plays itself
  ([#8](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/issues/8)). Before such an app plays something,
  Windows reads the list of all that LibreCodec opens, and twice as many names take four times as long. There were more
  than 1200, and now there are about 80. On our test computers, a song starts after half a second in Windows 10 and after
  1.3 seconds in Windows 11, nearly as soon as without LibreCodec.
- An automatic update leaves photos to the app that opens them for each user, even if Windows itself cannot see it.
- Programs that make thumbnails of pictures in the older way, such as SageThumbs, keep doing so. So does Paint.NET
  for DDS when Windows finds it among the programs offered for these files.
- Drill files from Allegro show holes, including repeated ones, rather than lines from one hole to the next. If the
  file does not give the coordinate precision, the thumbnail can only estimate the relative sizes of the holes.
- Removing LibreCodec leaves the file kinds entered by other programs in Explorer alone. It also gives readers a moment
  to let go of the library so it is not left behind.
- Updating from 0.15.0 keeps the SVG type registered by Windows and recognises the older Visio template type even
  though it shares an extension with Targa. Setup does not try to reconstruct an unknown file association.

## [0.15.0] - 2026-12-29

**From this version on, LibreCodec updates itself.** Install it once more over the version you have, and you get every
new one without doing anything. It also opens more files than ever.

### LibreCodec keeps itself up to date

- **New versions are installed automatically.** Once a day Windows looks for a new stable version on GitHub, checks its
  SHA-256 checksum and installs it, without windows or questions. Test versions are left out, and nothing is downloaded
  over a connection with a data limit. `lcctl status` shows when the last check was.
- In `C:\Program Files\LibreCodecs`, `lcctl update` installs a new version at once, and `lcctl update --check` only
  shows whether there is one.
- `lcctl update --automatic off` ends the automatic updates, and later versions respect that. For companies,
  `lcctl install --all-users --no-updates` leaves them off from the start.
- Other users of the computer do not have to run `lcctl install` any more: what Windows keeps for each of them, such as
  the formats that Store apps accept, is set up when they log on.
- If something goes wrong while a new version is being installed, such as a full disk, the old one stays complete.

### Many more files

![Which files play: Windows alone, with 0.14.0 and with 0.15.0](https://raw.githubusercontent.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/v0.15.0/docs/images/0.15.0-formats.png)

- **Of 3912 films and sounds from the collection of FFmpeg, the engine of the Windows 11 media player now plays 3875.**
  With 0.14.0 it plays 3094, and 985 without LibreCodec. Everything that played before still does. Some of them are for
  testing FFmpeg, and most are what users have sent to its developers over the years, often because something was wrong.
  Nearly everything that is left is damaged, protected or no film at all. Each file was also read to its end, and its
  pictures and its sound were compared with those of FFmpeg.
- **Recordings that nobody has finished** know how long they are, and you can jump in them: what a browser records, and
  what OBS Studio or a camera leaves behind when it is interrupted, in `.mp4`, `.mkv`, `.webm`, `.avi` and `.flac`
  files.
- So do **films without a container**, like `.h264`, `.hevc`, `.vvc` and `.m2v` files, however large they are.
- **Television and cameras:** the sound of the new American television (AC-4) and the pictures of the Chinese one
  (AVS+), recordings of TiVo and MythTV, surveillance cameras (`.dav`), GoPro and Insta360 (`.lrv`, `.360`, `.insv`),
  Magic Lantern (`.mlv`), Phantom (`.cine`) and telescopes (`.ser`).
- **Editing:** DNxUncompressed, ProRes RAW, SpeedHQ, Dirac and VC-2, DXV, NotchLC, Sheer, Media 100 and most of what
  editing programs, capture cards and screen recorders have ever written.
- **RealMedia** from the time of the telephone. Such films exist several times in a file, for slow and for fast
  connections. LibreCodec chose the first one, and most of the time there was nothing in it.
- **Flash films** (`.swf`) and the recordings of **Windows Media Center** (`.wtv`, `.dvr-ms`).
- **Games and old computers:** Bink, Smacker, FLIC and about a hundred other formats of films and sounds.
- **Music that consists of notes** (`.mod`, `.xm`, `.s3m`, `.it`, `.mptm` and others) and **the music of game consoles**
  (`.nsf`, `.spc`, `.vgm`, `.gbs` and others). If there are several pieces in a file, they follow each other.
- **Speech and rare sounds:** dictation machines (`.dss`, `.ds2`), telephones, Bluetooth, SACD, DVD-Audio, MiniDisc and
  more lossless formats.
- **Pictures:** drawings (`.svg`, `.svgz`) have thumbnails in Explorer. So have pictures from telescopes (`.fits`),
  Photo CD, the Macintosh (`.pict`), the Amiga (`.iff`) and Unix (`.xpm`, `.xwd`), and WebP where Windows does not know
  it.
- **A double click** opens 246 kinds of files in the media player of Windows 11, instead of 75, if no other program is
  responsible for them. 38 more have the same ending as something else, like `.spc`, which is also a certificate.
  The player opens those when somebody asks it to.

### Fixed

**Sound**

- Films in several languages start in the one they recommend, or else in yours. Windows does not look at that.
- Films from large cameras and editing programs, with one sound for every microphone, were often silent, because Windows
  plays the last one.
- The sound of DVDs that have both LPCM and DTS, such as concerts, was nothing but noise. And discs in several languages
  offer all of them, not just one.
- Copies of music CDs with DTS or Dolby Digital in `.wav` files were loud noise. So was sound with 64 bits.
- Films without a sound, or with nothing but sound, because one of the two has an unusual name: many old QuickTime
  films, those from cheap cameras, and what some programs for converting films have made. If nobody can decode one of
  the two, there is at least the other.
- Surround sound in Apple Lossless was silent. The sound of some old QuickTime films was, too, and in others it
  stuttered.

**Pictures**

- Films with 256 colours in `.avi` files were black after the first picture, or had wrong colours. QuickTime films with
  256 colours were black if Windows did not know their name, as with `.qt` files.
- Uncompressed films in `.avi` files were askew if their width was unusual.
- Motion JPEG without colours, and films in QuickTime files that begin with a photo, had no pictures.

**Everything else**

- `.avi` files without an index ended where they were damaged, for example a download that was never complete. Now they
  go on after that.
- Recordings of stations on the web in `.wmv` and `.asf` files, and what was cut out of a film into an `.mkv` file, were
  black until the time at which they had begun, which could take days. They start at once now, and it is possible to
  jump in them.
- Recordings of web radio and live recordings in RealMedia stood still where their times jump.
- Shorten files (`.shn`), in which people have shared many concerts, have a length now, and it is possible to jump in
  them.
- Files that do not say how long they are, such as `.aac` and `.qcp`, show the right length. It used to be an estimate
  from the first seconds, which was often far off.
- Sound and pictures in `.mkv` files that are compressed with LZO or bzip2 were nothing but noise.
- A jump in the recording of a browser could lead back to its beginning.
- Films with copy protection are left to Windows in every kind of file, so that it can say what is the matter.
- An impossible date in a damaged file ended the program that had opened it.

### Safer

- All that is new was tried with more than a million damaged files, while the compiler watched every access to the
  memory. This has found errors in FFmpeg and in the libraries for the music of consoles and for drawings. They are
  corrected here.
- A drawing cannot open other files or tell another computer who is looking at it, and gives up when it asks for too
  much work.

## [0.14.0] - 2026-12-29

Films that used to stutter in 4K play smoothly, and installing LibreCodec takes one command. Nothing changes in how you
use it: install it over the version you have.

![How three films in 4K play with 0.13.0 and with 0.14.0](https://raw.githubusercontent.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/v0.14.0/docs/images/0.14.0-playback.png)

### Smoother films

- **Motion JPEG 2000 in 4K**, as cameras and archives use it, shows all of its pictures instead of less than half. It
  starts in half a second instead of almost two, and goes on half a second after a jump instead of almost three. The
  pictures are the same as before, to the last bit.
- **HEVC with 12 bits in 4K** shows all of its pictures as well. If the graphics card of the player cannot decode it in
  Windows, as is the case with an RTX 4070, the one inside an Intel processor does the work.
- **Computers that are too slow for a film** drop some of its pictures early, instead of falling behind and then standing
  still. With only two processors at work, a film in HEVC with 60 pictures per second in 4K shows twice as many as
  before, and its longest pause is 0.16 seconds instead of 1.25.
- **GoPro CineForm in 4K** starts in about a third of the time and needs 0.9 GB of memory instead of 2.2.
- **Films with 10 bits**, like ProRes and those of many cameras in H.264 and HEVC, are less work for the processor in
  programs that want 8 bits: up to half with ProRes, and up to four fifths if the graphics card decodes them.

![How fast the decoders are, 0.13.0 and 0.14.0](https://raw.githubusercontent.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/v0.14.0/docs/images/0.14.0-speed.png)

The [measurements](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/blob/v0.14.0/docs/performance.md) of
all formats, and how they were made, are on a page of their own.

### Easier to install and to check

- One command in PowerShell installs or updates LibreCodec:
  `irm https://raw.githubusercontent.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/main/install.ps1 | iex`. It
  downloads the latest release, checks its SHA-256 checksum and installs it for all users.
- [Scoop](https://scoop.sh) can install it as well:
  `scoop bucket add librecodec https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS`, then
  `scoop install librecodec/librecodec`. Every release is installed and removed with Scoop before the bucket offers it.
- Every release lists the SHA-256 checksums of its files in `SHA256SUMS.txt`.
- The command that verifies a download names the current repository,
  `--repo tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS`. Versions up to 0.14.0-alpha.1 are verified with the old name,
  `tiadiff/librecodecs`.
- Test versions, like 0.14.0-alpha.1, are published as pre-releases, so that the latest release is always a stable one.

### For those who want to know more

- `lcctl probe <file> --details` also shows the work of the processor for every picture, the format of the pictures and
  which graphics card was at work.
- `lcctl probe <file> --p010` asks for pictures with 10 bits, and says so if the graphics card has none.

### What is not good enough yet

- Films for the cinema, JPEG 2000 in 4K with 12 bits, start four times as fast and pause for 0.3 seconds instead of 3,
  but still lose pictures. They need 24 per second, and a Core i7-11700K decodes 17 to 23, depending on what else is
  running.
- FFV1 and CineForm in 4K have little to spare: 44 and 31 pictures per second.
- All of this was measured on one computer. Reports from others are
  [welcome](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/issues).

## [0.13.0] - 2026-12-27

### New name, same installation

**HEVC, HEIC, & More LibreCodec** is the new name of LibreCodecs. You will see it in the installer, in Windows
Settings, in the file properties and in `lcctl version`. Run the installer to update an existing copy. The installation
folder, decoder identifiers and commands have not changed.

### If you are upgrading from 0.9.0

This build includes all changes through 0.12.0. Highlights:

- Firefox can play HEVC and use hardware decoding for AV1 on supported graphics cards.
- Explorer shows more media properties and album covers. A double click opens more video and audio formats in the
  Windows media player if no other app is assigned.
- The installer is smaller. The release workflow checks the archive and the installation with Microsoft Defender.
- Supported graphics cards can decode HEVC with 4:2:2, 4:4:4 and 12-bit colour. HEVC playback uses less memory, and
  the CPU can resume decoding at the next frame if the GPU stops.
- Fixes cover colour handling, seeking, playback on older Windows builds and removal of previous installations.

See the [full changelog](https://github.com/tiadiff/librecodecs/blob/v0.13.0/CHANGELOG.md) for details by version.

## [0.12.0] - 2026-12-27

### Added

- HEVC with 4:2:2, as cameras record it, with 4:4:4, as programs record the screen, and with 12 bits is decoded by the
  graphics card if it can. `lcctl status` shows what each card knows.
- If the card of the player does not know 4:2:2, as is common with NVIDIA and AMD, the one in an Intel processor decodes
  films that are larger than Full HD. With an RTX 4070 and a Core i7-11700K, a film in 4K with 60 pictures per second and
  215 Mbit/s could now have 110 of them instead of 63, and each is 8 ms of work for the processor instead of 186.

### Changed

- Films in HEVC take about half as much memory of the graphics card, or of the computer if the card is in the processor:
  330 MB instead of 640 for 4K with 10 bits.
- Films with 4:2:2 that the processor decodes, like ProRes, DNxHR and those of many cameras in H.264, are faster by a
  quarter to a half in 4K.
- The colours of films with 4:4:4 or RGB are where players expect them if they want them in a lower resolution: half a
  pixel further to the left. That is closer to the original.

### Fixed

- Films that do not say anything about their colours look right. Windows takes the colours of HD for all with 10 bits,
  also for small ones like many anime, and those of older television for films in HD without their black bars.
- Some films had wrong pictures when a graphics card decoded them:
  - HEVC whose pictures refer to nine or ten others. x265 can make that, although the standard only allows eight. No
    graphics card can decode it, but they show something else instead of saying so.
  - VP9 that changes its size without a key frame, as in recorded video calls.
  - AV1 that goes on with larger pictures.
- If the graphics card gives up in the middle of a film, the processor goes on with the next picture. It used to begin
  with the next key frame, and until then the picture stood still.
- HEVC with 12 bits and very low quality has the right brightness. This is one of the corrections of FFmpeg.
- Before version 24H2 of Windows 11, apps with the player of Windows could not open films with 10 bits and the colours of
  older television while there was no place for the pictures, for example to only hear the sound.

## [0.11.1] - 2026-12-26

### Changed

- Microsoft Defender checks every version before it is published: the archive, the programs in it, and what they do while
  they are installed and removed. Somebody has told us that it had deleted one
  ([#1](https://github.com/tiadiff/librecodecs/issues/1)). When we tried, it did not object to any of them, also with its
  strictest settings, so we cannot tell what the reason was.
  [This page](https://github.com/tiadiff/librecodecs/blob/main/docs/code-signing.md#antivirus-programs) says what to do
  if a virus scanner complains.
- A double click on `lcctl.exe` tells how to install LibreCodecs. So far its window vanished at once.
- Colour profiles in pictures are read with version 2.20 of Little CMS, which corrects mistakes with damaged ones.

### Fixed

- The download has 12.8 MB instead of 19.5, and LibreCodecs takes 30 MB of the disk instead of 47. Since version 0.9.0,
  the control tool contained all decoders, and it does not use any of them.

## [0.11.0] - 2026-12-26

### Added

- A double click on a film or on music that only LibreCodecs can open starts the media player of Windows 11, if no other
  program is responsible for it. So far Windows asked for a program, for 49 of the 75 file types.
- Explorer shows how long these files take, how large their pictures are and how many bits they need, and the title, the
  artist, the album and the other tags of music, also in the search. Windows did that for 13 of these file types.
- The cover of music in these formats is its thumbnail in Explorer.

### Fixed

- Players could not jump in `.ivf` files that FFmpeg has made from other files, because their length was wrong. In
  `.amv` files they could not jump at all.
- 32-bit programs did not show how large the pictures in the new formats are when somebody opens or saves a file.
- Whoever replaced an installation for one user by one for all users had no program for the rarer pictures any more.
- When somebody goes back to an older version for a while, the entries of the newer one are removed later all the same.

## [0.10.0] - 2026-12-26

### Added

- Firefox plays films in HEVC, also with 10 bits, HDR or 4:2:2. It has no decoder for them, and did not accept the one of
  LibreCodecs so far. No extension from the Store is needed, but a graphics card that can decode HEVC. AV1 is now
  decoded by the graphics card there, too.

### Changed

- Players know from the beginning when a broadcast in HEVC has 10 bits.

## [0.9.0] - 2026-12-25

This version is about the pictures that Windows does not know at all. It was tried with 703 of them, from the
collections with which FFmpeg, `libjxl`, OpenEXR, OpenJPEG and a library for Photoshop files are tested. 678 open.

### Added

- Pictures in JPEG XL, JPEG 2000, Photoshop (`.psd` and `.psb`), OpenEXR, Radiance HDR, Targa, QOI, PCX, Netpbm, DPX,
  SGI and Sun raster, for all programs that use the Windows Imaging Component. Explorer shows thumbnails of them, and how
  large they are.
- A double click opens JPEG XL pictures in Photos. The others open in Windows Photo Viewer, if no other program is
  responsible for them.
- OpenEXR and Radiance HDR files contain light instead of colours. It is adapted to the screen so that what is brighter
  than paper can still be told apart. If there are several pictures in an OpenEXR file, the finished one is shown.
- Photoshop files with every kind of colour except *Multichannel*, also with transparency and in CMYK, Lab or with more
  than 8 bits. What is shown is the picture that Photoshop stores for other programs. If it was told not to do that,
  there is only a thumbnail.
- `lcctl probe` also describes pictures.

### Changed

- FFmpeg contains 146 corrections that its developers have made since version 9.1, most of them for damaged files.

### Fixed

- After an update, Explorer went on making thumbnails with the old version as long as any folder was open.
- In recordings with bad reception the picture could stop for good, while the sound went on.
- In the films of DVDs, one picture was missing after every jump.
- In AV1 films with Dolby Vision, FFmpeg read up to three bytes that do not belong to the film.

## [0.8.1] - 2026-12-25

### Changed

- Files with several languages start with the sound in the language of the user, unless they recommend another one. With
  version 0.8.0, recordings of some Italian stations started in English, because that comes first there. Windows itself
  takes any of them.
- Players show the names of these languages, as they do with subtitles, and mark a sound on which somebody describes the
  pictures with *AD*. Tracks with the same title also have their language.
- The languages of a DVD are in the order of the disc, and not in the one in which they come first.

### Fixed

- Subtitles of which the file does not even tell the language were an empty line in the media player of Windows 11. Now
  they have a number.

## [0.8.0] - 2026-12-25

This version is about subtitles. Players now offer those of television and DVDs, of which Windows shows none. It was
tried with recordings of stations from eight countries, whose teletext was compared with what CCExtractor makes of it.

### Added

- The subtitles of recordings from television, like `.ts` and `.m2ts` files. Teletext, such as page 777 of Italian
  stations, has its colours and its place on the screen, and the letters of its country: Latin, Cyrillic or Greek. The
  pictures of DVB also work in `.mkv` files.
- Pages of teletext with subtitles that the station does not announce, as many of them do. LibreCodecs finds them.
- The subtitles of DVDs, like `.vob` files, wherever the first one comes. Which colours they have is not in the file, but
  the outline of the letters can be recognised, and is dark.
- Players show the name of the language of subtitles instead of its code, the page of teletext, and which ones are for
  the deaf. If the file does not tell how several of them are different, they have numbers.
- Thumbnails of `.ivf` files. Windows knows that they are films, but does not show anything of them.

### Fixed

- The subtitles of Blu-ray Discs had wrong colours, such as light blue instead of yellow, because Windows mixes them up.
  Some also stayed on the screen when others followed them quickly.
- Where a recording ends and another one begins in the same file, the film stopped for up to a second, and in a few cases
  the sound did not fit to the pictures any more.

## [0.7.0] - 2026-12-25

This version is about photos. LibreCodecs now reads HEIC and AVIF files itself instead of asking FFmpeg, and was tried
with 466 of them from phones, cameras and the collections for testing such programs. All of them open, except for seven
that are broken on purpose.

### Added

- Pictures that are cut out of larger ones, made of others, or laid on top of each other; pictures in several layers,
  stored in several pieces, or as the difference to others; and pictures in these files that are coded with H.264, VVC,
  JPEG or JPEG 2000.
- Photos that are not complete, because the disk was full or the connection was lost. The part that is there is shown.
- Photos without colour that have more than 8 bits also open with the HEIF Image Extensions of Microsoft.

### Changed

- HEIC and AVIF pictures in sRGB, such as those from the web or from programs that convert photos, have the right
  colours in programs that use the HEIF Image Extensions of Microsoft, like Photos and Paint. Greens were too dark and
  reds too bright there: the extensions use the wrong matrix, unless they get such a picture with 10 bits.
- Thumbnails of many photos appear much faster, because the small version inside is used if it is good enough. For a
  photo with 200 megapixels it takes 14 ms instead of 580.
- Thumbnails of photos with more colours than usual, like those of iPhones, have the right ones.

### Fixed

- Films and photos without colour had too little contrast: black was dark grey, and white light grey.
- Films in 4:4:4 with an unusual matrix, such as YCgCo, did not play at all.
- Pictures with an odd width or height had a strip at the edge that does not belong to them.
- The opacity of some HEIC pictures was a little wrong.
- The colours of HEIC photos were shifted by half a pixel.

## [0.6.0] - 2026-12-24

This version was tried with 322 recordings from receivers, camcorders and DVDs, most of them sent in by people who had
trouble with them. The media session of Windows, with which many programs work, plays 148 of them alone, 253 with
version 0.5.0, and 304 now.

### Added

- Recordings whose clock starts over. The clock of a broadcast does that every 26.5 hours, so it happens in one of 13
  recordings that last two hours. It also does where somebody has put several recordings into one file, like the clips
  of a camcorder, and in `.vob` files with more than one film. From there on, Windows loses the pictures. LibreCodecs
  opens such files now, and plays them to the end.
- Recordings that Windows refuses, or opens and plays nothing of: without the tables that say what is in them, without
  a clock, with packets of 204 bytes, or with something in front of the first packet, as on Video CDs.
- Recordings that begin with a few packets from before, which the receiver still had in its memory. Windows believes
  that they last for a day.
- `.evo` (HD DVD), `.vro`, `.trp` and `.tp` files. `.mod` and `.tod` files of camcorders are looked at like the others
  that Windows opens itself.
- Files with the wrong name, such as an MP4 file that is called `.avi`, in programs that go by the name. The media
  player of Windows 11 finds the right source for them itself.
- MPEG in `.avi` files that have a number instead of the name of the format.

### Changed

- If somebody has recorded a whole channel, only the first of its programs is played, as Windows does it. They were all
  offered together so far, but they do not even agree about the time.
- `install.cmd` says what it is going to change, and how to get rid of it, before Windows asks for permission.

### Fixed

- In files with several recordings, the duration was wrong, and jumps only led to the first one or anywhere.
- One damaged time at the beginning of a recording could move the sound or the pictures by hours.
- After a jump in a broadcast, the decoder got some pictures that it could not decode.

## [0.5.0] - 2026-12-24

For this version, 946 files with every combination of a format and a kind of file were played, listened to and looked at.
What follows are the ones that people really have.

### Added

- VC-1, the third format of Blu-ray Discs. Windows does not see it in `.m2ts` and `.ts` files, and refuses it in `.mkv`
  and `.avi` files that FFmpeg has made.
- The subtitles of Blu-ray Discs in `.m2ts` files. Windows plays such files, but does not see them.
- More files that Windows opens and then cannot play, or plays without sound:
  - `.m2ts` and `.ts` with TrueHD, with which some programs played noise, with Opus, and with MP2, MP3, AAC, DTS or
    MPEG-4 that is not announced the way Windows wants it. In files shorter than 256 KiB also DTS and MP3;
  - `.mpg` and `.vob` shorter than 3 MiB, or with other pictures than MPEG-1 and MPEG-2;
  - `.mp4` with Apple Lossless from FFmpeg and programs that use it, and `.mov` with Dolby Digital or DTS.

### Changed

- H.263 is decoded by LibreCodecs, also where Windows has a decoder. That one accepts H.263+, and never shows a picture
  of it.

### Fixed

- DTS from DVDs had gaps: every second piece of it was lost.
- The colours of films that only say which matrix they were made with were slightly wrong in players.
- H.264 and HEVC without a container, as surveillance cameras record it, was played many times too fast after the first
  two seconds if the stream does not tell its rate.
- When two recordings were put together in a file LibreCodecs opens, players stopped where the second begins.

## [0.4.0] - 2026-12-24

### Added

- Dolby Vision in the right colours. Films in profile 5, which streaming services use, and their counterpart in AV1
  were purple and green so far. Now they are shown as HDR10, in players as well as in the thumbnails of Explorer. The
  graphics card does the work, and the processor where that is not possible.

## [0.3.0] - 2026-12-24

### Added

- Subtitles inside of films. Players also offer them for the files LibreCodecs opens now: SRT, WebVTT, ASS, the text in
  `.mp4` files, and the pictures of Blu-ray Discs and DVDs. This needs Windows 11, or Windows 10 from version 2004.
- Windows plays `.mp4` and `.mov` files with text, and `.mkv` and `.webm` files with WebVTT, but does not see these
  subtitles. LibreCodecs opens such files instead.
- `.avi` files that Windows opens and then cannot play: those with sound in FLAC, for which it waits forever, and those
  with H.264 in 10 bits or 4:2:2, or MPEG-2 in 4:2:2.
- Players know the languages of the sound in files LibreCodecs opens.

### Changed

- MPEG-4 (DivX, Xvid) is decoded by LibreCodecs, also where Windows has a decoder. That one leaves two of three pictures
  black when FFmpeg has made the file with B-frames, as many converters do.

### Fixed

- Windows shows the pictures of `.avi` files with H.264 in the wrong order if there are B-frames. LibreCodecs opens these
  files now.
- In `.avi` files with B-frames and in some old `.mov` and `.rm` files, every picture was shown a little too late, and
  the last ones out of order.
- Programs that only play the sound of a film, or say later where to show it, waited forever.
- A film did not come to its end when it was paused shortly before.

## [0.2.0] - 2026-12-24

**Please update from 0.1.0.** With that version, most players only play fragments of `.flac` files.

This version has been tried with the 1675 files FFmpeg is tested with, which come from thirty years of cameras,
broadcasts and programs. The media session of Windows, with which many players work, plays 248 of them alone and 1410
with LibreCodecs. Much of what follows comes from there.

### Added

- Files that Windows opens and then cannot play, or plays without sound. LibreCodecs looks at `.mp4`, `.mov`, `.mkv`,
  `.ts`, `.m2ts`, `.mpg`, `.vob`, `.aac` and `.flac` files before Windows does, and only takes over those with
  - H.264 with 10 bits, 4:2:2 or 4:4:4, and MPEG-2 with 4:2:2;
  - AAC with more than six channels, or with 5.1 channels in another order, as FFmpeg makes it from Dolby Digital;
  - MP2, PCM and the sound of the first QuickTime versions in `.mp4` and `.mov`;
  - ProRes, DNxHD, FFV1, True Audio, WavPack, surround sound in Apple Lossless and others in `.mkv`;
  - MPEG-4, VVC and AVS in broadcasts, and the PCM of Blu-ray Discs;
  - FLAC with 32 bits.
- PNG as video, the AMV files of portable players and the JPEG of cameras with Sunplus chips.
- PCM with more than one channel in `.mkv` files.
- Store apps, like the media player of Windows 11, also play the files Windows cannot open itself, such as `.flv`,
  `.mxf`, `.rm` and `.ape`.
- Many more names under which cameras, recorders and converters store H.264, MPEG-4, MPEG-2 and Motion JPEG.
- Uncompressed video with 10 bits (v210) in `.avi` files.
- `lcctl probe` tells how much sound there is.

### Changed

- Store apps work without the developer mode of Windows. They need an installation for all users now, and every other
  user of the computer has to run `lcctl install` once.
- Opus is decoded by LibreCodecs, also where Windows has a decoder. That only knows mono and stereo, and many players
  showed nothing of films with surround sound in Opus.
- FLAC is left to Windows, apart from files with 32 bits.

### Fixed

- `.flac` files had gaps in most players, and ended after a fraction of their time.
- Jumping to another place could end the playback with an error or let it wait forever, in files LibreCodecs opens
  itself. Some files could not be moved in at all, such as old ones of RealAudio, started a little too late after going
  back to the beginning, like `.mpg`, or froze, like those with Sorenson Video 3.
- Microsoft and IMA ADPCM and G.711 did not play at some sampling rates, among them 16, 32 and 48 kHz.
- Compressed sound in `.wav` and `.avi` files crackled if the headers were a little wrong.
- Apple Lossless in `.m4a` files did not play any more in programs with the media engine of Windows.
- Sorenson Spark in `.flv` files did not play there either.
- Apple Intermediate Codec, Microsoft Video 1 with 16 bits, TechSmith Screen Codec 2 in `.avi` files and `.caf` files
  made by Apple did not play.
- H.264 without a container lost its first pictures.
- Lossless H.264 went to the decoder of Windows, which cannot decode it.
- The edges of videos that are to be cropped were not always cut off where they should be.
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

[0.16.0]: https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/releases/tag/v0.16.0
[0.15.0]: https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/releases/tag/v0.15.0
[0.14.0]: https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/releases/tag/v0.14.0
[0.13.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.13.0
[0.12.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.12.0
[0.11.1]: https://github.com/tiadiff/librecodecs/releases/tag/v0.11.1
[0.11.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.11.0
[0.10.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.10.0
[0.9.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.9.0
[0.8.1]: https://github.com/tiadiff/librecodecs/releases/tag/v0.8.1
[0.8.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.8.0
[0.7.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.7.0
[0.6.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.6.0
[0.5.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.5.0
[0.4.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.4.0
[0.3.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.3.0
[0.2.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.2.0
[0.1.0]: https://github.com/tiadiff/librecodecs/releases/tag/v0.1.0
