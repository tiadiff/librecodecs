# LibreCodec on the desktop

This branch only. The `Desktops` workflow boots a disposable Windows Enterprise evaluation image under QEMU/KVM,
not the machine that runs the editor. Never run the guest scripts on a working computer. The trial account, passwords,
installation of other programs, automatic sign-in and shutdown all belong to that temporary guest. No activation.

Push to `test/desktops-3` after setting `CANDIDATE` (a manual Release run) and `REVISION` (its full commit) in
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
registration was absent in the initial registry snapshot and present in the later one.

Compare the CRW and NEF fixtures against the unmodified Windows image. If Microsoft's Raw Image Extension is present,
only an identical rejection of those generated files already observed before installation can count as unchanged.
The real Canon EOS 10D and Nikon D70 photos must both have a thumbnail. They are from the public
[metadata-extractor sample collection](https://github.com/drewnoakes/metadata-extractor-images).

Host checks without a guest or a download: `python3 -B -m unittest discover -s tests/desktops`.
