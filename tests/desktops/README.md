# Targeted comparison of Opus playback

This diagnostic branch runs the `opus` case only. The full four-desktop gate stays on `test/desktops-7`.
Neither operation changes the release branch. Use the pinned candidate and public 0.15.0 as explained below.

A new Windows 10 or 11 guest runs the tests without LibreCodec, with 0.15.0 and after updating to the candidate.
A mono sine encoded into six channels mostly exercises the centre. Keep that control, add stereo and give each
of six channels a distinct tone. Copy the Opus packets unchanged into audio-only Matroska and a film with H.264;
check the packet digests and also try the Ogg audio file with just its extension changed. Check each input's hash
inside the VM. Run the same `lcctl probe --cpu` on each version of Windows, independently of the player.

The Windows peak meter detects any sound. To tell playback from a notification, `tones.py` also checks the virtual
USB card's stereo output in QEMU for the source frequencies in four consecutive 100 ms intervals. Only measurements
are kept, not the WAV. A downmix need not include the low-frequency effects channel and is **not** proof of discrete
surround playback. App activation, silence and reading an uncompressed track are different outcomes. The job checks
its controls and direct decoding separately from player-specific observations; read the three `output-*` reports.

# LibreCodec on the desktop

This branch only. The `Desktops` workflow boots a disposable Windows Enterprise evaluation image under QEMU/KVM,
not the machine that runs the editor. Never run the guest scripts on a working computer. The trial account, passwords,
installation of other programs, automatic sign-in and shutdown all belong to that temporary guest. No activation.

Push to a `test/desktops-*` branch after setting `CANDIDATE` (a manual Release run) and `REVISION` (its full commit) in
`.github/workflows/desktops.yml`. The workflow checks that run and its result before it shares the release with the
guest. The public 0.15.0 has a pinned checksum. Both the host and guest check the new package, and the test checks the
three installed binaries after the update. The workflow cannot publish or write to the repository. Every step is
part of the checked-out branch. No steps are fetched from other branches while Windows runs.

Each Windows version is installed twice, in parallel:

- **a** starts with 0.15.0 and its task, installs the new version, removes it, then repeats with other programs already
  installed. With them it also checks a fresh installation first, so a loss by 0.15.0 is distinguishable from a change
  by the candidate. At the end it reboots with automatic sign-in off to try the scheduled update before sign-in.
- **b** starts with 0.16.0, adds other programs afterwards, reinstalls through a task as Windows, and removes it.

The tests use the Store player shipped in the image and the classic Windows Media Player. Three attempts measure time
until the endpoint meter sees audio. A negative number is not a fast start: -1 means timeout, -2 an activation error.
The older Movies & TV app of Windows 10 can be silent on the surround Opus file. On Windows 10 the test also answers
the consent question. On Windows 11 it runs the same install.cmd elevated: the VM can leave the question on another
desktop. This is not an interactive installation test on that OS.

The archive `desktop-<system>-<case>` contains the checks, logs, screenshots, player and Explorer measurements, a
list of the programs actually installed and snapshots of the registry and file associations. A screenshot records
what was visible, not a claim that a file opened correctly. The elapsed time for an Explorer page includes the
cache queries. The `without` control measures only files the shell can draw by itself. The times are not benchmarks
of a physical computer. Optional downloads are not evidence that a program has been installed.

The old Windows photo thumbnail provider can be offered by LibreCodec for free names. Its removal is only a return
to normal if the slot was empty, was filled by our installation and becomes empty again. A similar check applies to
the Store player which can give way to a spreadsheet program for `.dif`. User choices are checked separately. Applications of Windows itself that
arrive during the measurement only count as additions if the initial slot was completely empty and the AppX
registration was absent in the initial registry snapshot and present in the later one. For the private extension
of File Explorer on Windows 10 the package name is a GUID. Check the application ID and company on the new
AppX class, not the display name. A new program path or thumbnail handler does not qualify.

Compare the CRW and NEF fixtures against the unmodified Windows image. If Microsoft's Raw Image Extension is present,
A compares all four with the clean desktop, recording identical refusals as unavailable, not as thumbnails. In B
the Store package is removed for the disposable Windows 11 test account only, before the baseline. The synthetic
files and the real Canon EOS 10D and Nikon D70 photos must then all have a thumbnail. The latter are from the public
[metadata-extractor sample collection](https://github.com/drewnoakes/metadata-extractor-images).

Host checks without a guest or a download: `python3 -B -m unittest discover -s tests/desktops`.

## First sound (#8)

The last job checks all four desktops for #8 separately from file associations. Compare three starts each of MP3,
MP4, HEVC with DTS in Matroska and a short H.264/AC-3 stream remuxed to M2TS. `playback.py` verifies that the
installations use a single candidate, reports the medians and fails if the new player is silent or has a median
900 ms or more above the native MP3 baseline. A new Windows image can take a long time on the first launch; all
individual times, including timeouts and activation failures, are in the artifacts. These checks do not include
commercial discs or encrypted streams. Third-party backups of file associations remain the property of that program;
the test checks both the saved references and the actual providers after removal.

The comparison also checks existing MIME types, perceived types and both views of Explorer's KindMap, including
updates from 0.15.0. In each guest the WIC probe records the decoder and dimensions chosen for two camera originals
and two synthetic files. A WIC result is not the same as a shell thumbnail or proof of how Photos displays a file.

Take the RAW baseline after the build arrives and check for the Store extension again when decoding. In the test
with programs installed later, a removed perceived type must have two matching ownership entries and no prior value.
The class and MIME type added by the new editor must remain intact. There is no per-extension exception.
