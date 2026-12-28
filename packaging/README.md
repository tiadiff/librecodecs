# Scoop

LibreCodec can also be installed with [Scoop](https://scoop.sh), from the bucket in this repository:

```powershell
scoop bucket add librecodec https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS
scoop install librecodec/librecodec
```

Scoop downloads the archive of the release from GitHub and runs `lcctl.exe install --all-users` from it, as
`install.cmd` does. So LibreCodec ends up in `C:\Program Files\LibreCodecs` for all users, Store apps can use it, and
Windows asks for permission. Scoop starts the program directly, so SmartScreen does not ask about it first, as it does
for `install.cmd`. `scoop uninstall librecodec` runs `lcctl.exe uninstall --all-users`. On `scoop update` the new
version is installed over the old one.

## The files

- [templates/scoop/librecodec.json](templates/scoop/librecodec.json) is the manifest, with `__VERSION__` and
  `__SHA256__` where the version and the SHA-256 checksum of `HEVC-HEIC-and-More-LibreCodec-<version>.zip` go.
- [render.ps1](render.ps1) fills it in, into `build\packages`:
  `.\packaging\render.ps1 -Version 0.13.0 -Sha256 b1b979d45b98727c29713441bfd204312b41574d6cb3233eb17c0d26a5a3269f`
- [bucket/librecodec.json](../bucket/librecodec.json) is what Scoop reads: the template filled in for the latest
  version. The workflow keeps it up to date, and checks that it matches the template.
- [test.ps1](test.ps1) installs LibreCodec with Scoop, checks the entry in Settings and `lcctl status`, and removes it
  again. Like `tests\installation.ps1` it needs an administrator and changes the system: it is meant for the computers
  of GitHub, not for one you work with.

## The workflow

[packages.yml](../.github/workflows/packages.yml) runs after the release workflow has published a tag. It fills in the
template with the checksum of the published archive, then installs and removes LibreCodec with Scoop on a fresh
Windows Server 2025. Only if that works, and only for a version without a hyphen, it commits the new manifest to
`bucket/librecodec.json` on main. Nothing has to be set up for that.

Pull requests that change `packaging/` or `bucket/` run the test with the latest release. Started by hand, in
*Actions > Packages > Run workflow*, it tests any release, and updates the bucket only if *publish* is ticked.

## WinGet and Chocolatey

Both would need someone to sign up: an account at Chocolatey, and for WinGet a token and the Contributor License
Agreement of Microsoft. WinGet would also need signed programs. It starts `lcctl.exe` through the shell, so SmartScreen
asks before the unsigned program runs, and a silent installation waits for an answer. Manifests for both were tried in
pull request #3; its commits still contain them.
