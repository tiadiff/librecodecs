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

## Checks added for the combined 0.16.0 candidate

On every VM, read the same public ExifTool FujiFilm RAF through the shell thumbnail API. Each request has a fresh
path, no icon fallback and an independent comparison with the embedded Exif JPEG. Record the pre-installation
result, the Store RAW package and the associated provider. Where the Store already supplied no usable image, keep
that observation separate from the positive controls on systems without its RAW provider.

On both upgrade VMs, use the same probe executable before and after updating. Check the actual audio payload in Ogg,
a renamed Ogg, Matroska audio and Matroska video; verify the hashes again in Windows. The difference between the
players and a successful Media Foundation decode matters. Look for sustained tones at the virtual stereo output,
not a click. The six separate channels including LFE are tested in the product suite. Audio capture stays in the
throwaway machine's work area, not in the uploaded reports.

The Ogg source in Web Media Extensions 1.0.20875.0 on Windows 10 omits OpusHead. In this exact case report the
failure separately, check the nonzero exit, HRESULT and diagnostic, and fail if the updated version loses a file
that played before. Do not count expected silence as successful playback. Matroska and stereo are positive controls.

## Validated Store reference (test/desktops-signal-clock-a805884)

This branch runs only on a push to its own name. It uses release build 53172011780. Keep the same grouped order,
three starts, player shutdown, 800 ms pause, peak threshold, 15 second timeout and MP3 reference. `players-*.json`,
the per-file decisions and the four-desktop job for #8 use the original total, never a time corrected for activation.

`startup-*.json` adds one row per Store start, even on silence or refusal. There are 48 in each full series, including
ProRes, and 12 in the shorter 0.15.0 comparison. Times in ms on the same stopwatch:

- `CallAt`: prepared shell items and activation manager, just before `ActivateForFile`.
- `ReturnAt`: immediately after that call. This is not necessarily the end of app initialization.
- `MeterAt`: the endpoint meter is ready. `MaxPollGap` includes time in the meter and the polling thread's sleep.
- `Total`: the original result, including startup, rounded as before. `EndAt` is the observation boundary, not a
  substitute for a negative result. Never subtract the return time from a timeout or a refusal.

Guest CPU busy percentages before and after return are system-wide. PID creation offset (wall clock), lifetime CPU
and `StartedUtc` are diagnostic context only. Missing counters are null. Neither CPU nor time after return identifies
a decoder: the app, media stack and endpoint can all be active. The probe checks the count, order, boundaries and
correspondence to every recorded duration. It writes the traces after the series; it makes no extra player starts.

### Extra validity checks on Windows 11 A and B

Use a second, already open peak meter and read only the virtual test render endpoint via WASAPI loopback. The
observer keeps packet timestamps and 440 Hz tone spans, not audio. There is no microphone or added CPU workload.
Before each block, send 500 ms of digital silence with SoundPlayer. This initializes neither player, nor a decoder for
the test files. A previous virtual device reported a nonzero peak with no audio packets for an entire native block.
An already active meter must not count as evidence of the test tone. Require a quiet endpoint before each block,
three valid MP3 starts in every series and a valid witness on every candidate start.

The pre-open meter observes the same threshold. Verify at least 20 ms of contiguous clean packets of the known 440 Hz
signal, without pre-roll activity, sample errors or uncertain timestamps. The observer only accepts left-channel
packets of at least 5 ms, peak above 0.0005 and at least 70% of energy at 440 Hz. Never bridge a discontinuity.
`Witness.ToneMs` is the start of the longest recognized contiguous span, not necessarily the first audible sample.
`Origin100ns` correlates the original stopwatch to the packet QPC clock after the original measurement. `AlignmentMs`
is the width of the synchronization interval, not device latency. The observation includes at most 200 ms beyond the
original end, inside the existing quiet interval. Keep negative results, and keep every overrun. A witness cannot
replace a failed original start, change a baseline or increase a time budget. A second audio client may change the
load; compare within the machine, not across machines as if they shared the same clock.

Windows 10 keeps the timer instrumentation, the original peak meter and the separate Opus output test. The known
Ogg issue on that player is not counted as an audible file. There is no Windows 11 witness on Windows 10.

### Earlier data, not part of this run

- 53265578989: original instrumented four desktops, including the Windows 11 A FLAC overrun. A separate control
  stopped responding before any installation and was repeated in 53271406972.
- 53274295412: extra Windows 11 signal experiment, invalid initial reference. The later diagnostic blocks do not
  supply a new baseline.
- 53279619132: calibrated independent Windows 11 test, including bounded sensitivity checks after the original trials.
  That workload and the additional trials are not run in this matrix.
