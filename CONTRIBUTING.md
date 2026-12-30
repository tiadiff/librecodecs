<p align="center">
  <a href="SHOWCASE.md"><strong>🖼️&nbsp;Showcase</strong></a>
  |
  <a href="README.md"><strong>📖&nbsp;README</strong></a>
  |
  <strong>👥&nbsp;Contributing</strong>
</p>

# Contributing

Thank you for your interest. Bug reports, files that do not play and pull requests are all welcome.

## Reporting a file that does not play

Please include

- the output of `lcctl version`, `lcctl status` and `lcctl probe <file>`,
- the program you have used, and its version,
- the file or a short piece of it, if you may share it. `ffmpeg -i input -c copy -t 5 piece.mkv` cuts one out without
  changing the streams.

## Building

`build.ps1` builds everything into `dist`, and `build.ps1 -Test` runs the tests as well. For daily work, set
`VCPKG_ROOT` to a clone of [vcpkg](https://github.com/microsoft/vcpkg) that contains the baseline in
`vcpkg-configuration.json` (`build.ps1` leaves one in `build\vcpkg`) and use the presets, in a developer command prompt
or in Visual Studio:

```powershell
cmake --preset x64
cmake --build --preset x64
ctest --preset x64
```

To try a build with other programs, register it where it is: `build\x64\bin\lcctl.exe install --in-place`. Programs
that have loaded the library keep it locked; for Explorer that is a `dllhost.exe`. Store apps, and files that need to be
[rescued](docs/architecture.md#files-that-need-to-be-rescued), only work with an installation for all users.

FFmpeg cannot be built in a folder with spaces in its path.

## Rules for the code

- C++20 without extensions, formatted with the `.clang-format` in this repository, no warnings at `/W4`.
- COM interfaces are held by `wil::com_ptr`, FFmpeg objects by the types in `src/common/ffmpeg.h`. Nothing is released
  by hand.
- Inside, errors are exceptions. No exception may leave a COM method: use `try`/`CATCH_RETURN()`.
- Data from files is not to be trusted. Check sizes before using them.
- The library must not print, write files, change the state of the process or start anything when it is loaded.
- Comments explain why, not what. Behaviour of Windows that is not documented belongs in
  [docs/architecture.md](docs/architecture.md).

## Adding a format

1. Add the FFmpeg decoder, and demuxer or parser if needed, to `ports/ffmpeg-decoders/components.cmake`.
2. Add a row to `src/codecs/codec_table.cpp` with the identifiers Windows and the common containers use.
3. For a file type Windows cannot open, add it to `src/setup/containers.cpp`. For a stream that Windows does not decode
   in files of its own types, look at `src/source/rescue.cpp`.
4. Add a sample to `tests/media/generate.ps1`, run the script for it, and use it in a test.

Formats that nobody uses outside of a single game or program are left out on purpose: every decoder is code that reads
untrusted files in other programs.

## Tests

The tests use the library directly and register it only inside their own process, so nothing on the computer changes.
An installed LibreCodecs has the same names, so it is hidden from that process: a test that loads it all the same
fails, because it would say nothing about the library that was built.
Tests for the graphics card are skipped when there is none. All samples are synthetic; please do not add footage of
others.

One test is disabled because it needs an installation for all users. It plays files under the rules for Store apps:

```powershell
build\x64\bin\lc_tests.exe --gtest_also_run_disabled_tests --gtest_filter=StoreApp.*
```

By contributing you agree that your work is published under the [MIT License](LICENSE).

## Publishing a version

1. Set the version in `vcpkg.json`, and give the changes in `CHANGELOG.md` a heading with the version and the date.
2. When the tests of `main` have passed, push a tag: `git tag v1.2.3`, then `git push origin v1.2.3`.

The [release workflow](.github/workflows/release.yml) builds the tag from the sources alone, tests it, installs and
removes what is in the archive, asks Microsoft Defender about it, and publishes it together with the source code of
FFmpeg. Started by hand, it does everything but the publication.
