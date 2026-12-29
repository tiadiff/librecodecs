# One command, or Scoop

Besides the archive of every release, LibreCodec can be installed with one command in PowerShell, or with
[Scoop](https://scoop.sh) from the bucket in this repository:

```powershell
irm https://raw.githubusercontent.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/main/install.ps1 | iex
```

```powershell
scoop bucket add librecodec https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS
scoop install librecodec/librecodec
```

Both download the archive of the release from GitHub and run `lcctl.exe install --all-users` from it, as
`install.cmd` does. So LibreCodec ends up in `C:\Program Files\LibreCodecs` for all users, Store apps can use it, and
Windows asks for permission. Both start the program directly, so SmartScreen does not ask about it first, as it does
for `install.cmd`. From then on it [keeps itself up to date](../docs/architecture.md#updates). Running the command
again, or `scoop update librecodec`, installs a new version over the old one as well.
Settings > Apps, or `scoop uninstall librecodec`, runs `lcctl.exe uninstall --all-users`.

## install.ps1

[install.ps1](../install.ps1) asks the API of GitHub for the latest release, compares the SHA-256 checksum of its
archive with the one GitHub has computed (or with `SHA256SUMS.txt` of the release), unpacks it into a temporary folder
and starts `lcctl.exe` from there. It runs in a script block of its own and never calls `exit`, so the PowerShell that
runs it keeps its settings and stays open, also after an error. It reaches users as soon as it is on main.

## The files for Scoop

- [templates/scoop/librecodec.json](templates/scoop/librecodec.json) is the manifest, with `__VERSION__` and
  `__SHA256__` where the version and the SHA-256 checksum of `HEVC-HEIC-and-More-LibreCodec-<version>.zip` go.
- [render.ps1](render.ps1) fills it in, into `build\packages`:
  `.\packaging\render.ps1 -Version 0.13.0 -Sha256 b1b979d45b98727c29713441bfd204312b41574d6cb3233eb17c0d26a5a3269f`
- [bucket/librecodec.json](../bucket/librecodec.json) is what Scoop reads: the template filled in for the latest
  version. The workflow keeps it up to date, and checks that it matches the template.

## The test and the workflow

[test.ps1](test.ps1) installs LibreCodec with Scoop or with install.ps1, checks the entry in Settings and
`lcctl status`, and removes it again. Or it installs the version before the latest one, and starts the task that updates
it. Like `tests\installation.ps1` it needs an administrator and changes the system: it is meant for the computers of
GitHub, not for one you work with.

[packages.yml](../.github/workflows/packages.yml) runs after the release workflow has published a tag. It fills in the
template with the checksum of the published archive, then installs and removes LibreCodec on a fresh Windows Server
2025: with Scoop, and if the tag is the latest release, with install.ps1 and by updating the version before it, because
those two always install the latest one. Only if that works, and only for a version without a hyphen, it commits the new
manifest to `bucket/librecodec.json` on main. Nothing has to be set up for that.

If the update of the version before it fails, computers with that version have the same problem. Then publish a release
that they can install; until then, they keep what they have.

Pull requests that change `install.ps1`, `packaging/` or `bucket/` run the test with the latest release. Started by
hand, in *Actions > Packages > Run workflow*, it tests any release, and updates the bucket only if *publish* is ticked.

## WinGet and Chocolatey

Both would need someone to sign up: an account at Chocolatey, and for WinGet a token and the Contributor License
Agreement of Microsoft. WinGet would also need signed programs. It starts `lcctl.exe` through the shell, so SmartScreen
asks before the unsigned program runs, and a silent installation waits for an answer. Manifests for both were tried in
pull request #3; its commits still contain them.
