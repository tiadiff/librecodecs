# Package managers

LibreCodec can also be installed with [Scoop](https://scoop.sh), and with [WinGet](https://learn.microsoft.com/windows/package-manager/)
and [Chocolatey](https://chocolatey.org) once they have accepted it. All three download the archive of a release from
GitHub and run `lcctl.exe install --all-users` from it, as `install.cmd` does. So LibreCodec ends up in
`C:\Program Files\LibreCodecs` for all users, Store apps can use it, and Windows asks for permission. Removing the
package runs `lcctl.exe uninstall --all-users`.

| | Package | Install with | Available |
|---|---|---|---|
| Scoop | `librecodec` in the bucket of this repository | `scoop bucket add librecodec https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS`<br>`scoop install librecodec/librecodec` | as soon as this folder is on main |
| WinGet | `tiadiff.LibreCodec` | `winget install tiadiff.LibreCodec` | after the first submission, below |
| Chocolatey | `librecodec` | `choco install librecodec` | after the first push and its moderation, below |

## The files

- `templates` holds the manifests, with `__VERSION__` and `__SHA256__` where the version and the SHA-256 checksum of
  `HEVC-HEIC-and-More-LibreCodec-<version>.zip` go.
- [render.ps1](render.ps1) fills them in, into `build\packages`:
  `.\packaging\render.ps1 -Version 0.13.0 -Sha256 b1b979d45b98727c29713441bfd204312b41574d6cb3233eb17c0d26a5a3269f`
- [bucket/librecodec.json](../bucket/librecodec.json) is what Scoop reads: the template filled in for the latest
  version. The workflow keeps it up to date, and checks that it matches the template.
- [test.ps1](test.ps1) installs LibreCodec with one of the package managers, checks the entry in Settings and
  `lcctl status`, and removes it again. Like `tests\installation.ps1` it needs an administrator and changes the system:
  it is meant for the computers of GitHub, not for one you work with.

## The workflow

[packages.yml](../.github/workflows/packages.yml) runs after the release workflow has published a tag. It fills in the
templates with the checksum of the published archive, then installs and removes LibreCodec with Scoop, Chocolatey and
WinGet on a fresh Windows Server 2025. Only if all of that works, and only for a version without a hyphen, it

- commits the new manifest to `bucket/librecodec.json` on main,
- proposes the version to [microsoft/winget-pkgs](https://github.com/microsoft/winget-pkgs) with
  [WinGet Releaser](https://github.com/vedantmgoyal9/winget-releaser),
- pushes the package to the [Chocolatey community repository](https://community.chocolatey.org/packages).

Without the secrets `WINGET_TOKEN` and `CHOCOLATEY_API_KEY` it skips WinGet and Chocolatey with a notice.

Pull requests that change `packaging/` or `bucket/` run the test with the latest release. Started by hand, in
*Actions > Packages > Run workflow*, it tests any release, and offers it only if *publish* is ticked.

## Once, for WinGet

WinGet marks the archive as downloaded from the internet and starts `lcctl.exe` through the shell. As long as the
programs are not signed, SmartScreen therefore asks before it runs, as it does for `install.cmd`: people choose
*More info* and *Run anyway*, and a silent installation waits for that answer. The checks of microsoft/winget-pkgs may
stop there too. Scoop and Chocolatey start the program directly, and Windows does not ask. The test in packages.yml
lets the computer of GitHub start it without asking, so that it can try everything else.

WinGet Releaser can only add versions to a package that is in winget-pkgs already. The first one is submitted by hand:

1. Fill in the templates for the latest release: `.\packaging\render.ps1 -Version 0.13.0 -Sha256 <checksum>`. The
   checksum is on the page of the release, next to the archive.
2. Check them: `winget validate --manifest build\packages\winget`
3. Submit them with [wingetcreate](https://github.com/microsoft/winget-create), which `winget install wingetcreate`
   installs: `wingetcreate submit --token <token> build\packages\winget`. It forks microsoft/winget-pkgs into your
   account and opens the pull request. The checks of Microsoft run on it, then a moderator merges it, usually within
   days.
4. Create a [classic personal access token](https://github.com/settings/tokens) with the scope `public_repo`, and save
   it in this repository as the secret `WINGET_TOKEN`, in *Settings > Secrets and variables > Actions*. The fork of
   winget-pkgs has to stay in the account of the owner of this repository.

## Once, for Chocolatey

1. Create an account on [community.chocolatey.org](https://community.chocolatey.org) and copy the API key from the page
   of your account.
2. Save it in this repository as the secret `CHOCOLATEY_API_KEY`.
3. The next stable release pushes the package. To push the latest release right away, start the workflow by hand with
   *publish* ticked. A person checks the first version, which can take days; later versions usually go through by
   themselves.

## When WinGet and Chocolatey have accepted it

Add their commands to *With a package manager* in README.md and README.it.md:

```powershell
winget install tiadiff.LibreCodec
```

```powershell
choco install librecodec
```

And their badges next to the others at the top of README.md:

```html
<a href="https://github.com/microsoft/winget-pkgs/tree/master/manifests/t/tiadiff/LibreCodec"><img src="https://img.shields.io/winget/v/tiadiff.LibreCodec" alt="WinGet"></a>
<a href="https://community.chocolatey.org/packages/librecodec"><img src="https://img.shields.io/chocolatey/v/librecodec" alt="Chocolatey"></a>
```
