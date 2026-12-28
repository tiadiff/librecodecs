# Code signing policy

**LibreCodec is not signed yet.** So Windows asks before it starts `install.cmd`, and *Smart App Control*, where it is
on, refuses to. A signature is planned. The rest of this page is already true without one.

## What is in a release

The archive contains `librecodecs.dll` for programs with 64 and with 32 bits, the control tool `lcctl.exe`,
`install.cmd` and the licences. Both programs are compiled from the source code in this repository and that of the
projects in [THIRD-PARTY-NOTICES.txt](../THIRD-PARTY-NOTICES.txt), which become a part of them. There are no programs
of others in the archive. The properties of the executable and both libraries show
**HEVC, HEIC, & More LibreCodec** and the version.

## Where it is built

[GitHub Actions](../.github/workflows/release.yml) builds every version from its tag, on a computer that GitHub sets up
for this purpose and deletes afterwards. It compiles the sources, runs all tests, installs LibreCodec from the archive,
decodes a few files, and removes it again. Only then is the archive published, without passing through the hands or the
computer of anybody. GitHub certifies this. To check it for a file you have downloaded:

```powershell
gh attestation verify HEVC-HEIC-and-More-LibreCodec-0.0.0.zip --repo tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS
```

Versions up to 0.14.0-alpha.1 were built before the repository got its current name: verify them with
`--repo tiadiff/librecodecs`. GitHub lists all
[attestations of this repository](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/attestations).

Newer releases also contain `SHA256SUMS.txt` with the SHA-256 checksum of every file. It shows that a download is
complete; where it comes from, only the attestation shows. In PowerShell, `Get-FileHash <file>` computes the checksum.

## Antivirus programs

Virus scanners do not only look for what they know. They also guess, and what they distrust most are programs that
nobody has seen before and that nobody has signed. Every new version of LibreCodec is one. So GitHub shows the archive
and everything in it to Microsoft Defender before it is published. [This script](../tests/defender.ps1) makes Defender
more suspicious than it usually is, lets it ask the servers of Microsoft, and lets it watch the installation. If it
objects to anything, the version is not published.

If your scanner complains all the same:

1. Find out whether the file comes from here, with `gh attestation verify` as above. If it does not, delete it.
2. Look up what the scanner calls it. *Windows Security* tells that in *Virus & threat protection > Protection history*.
   A name that ends in `!ml` comes from machine learning, which means that it is a guess.
3. Please
   [tell us](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/issues/new?template=something-else.yml)
   this name, the file, and the version of LibreCodec. You can also tell
   [Microsoft](https://www.microsoft.com/wdsi/filesubmission) that Defender is wrong. They look at the file and correct
   that for everybody.

There is no need to switch a scanner off, and we would not recommend it.

## Who decides

| Role | Who |
|---|---|
| Authors, who may change the source code | [tiadiff](https://github.com/tiadiff) |
| Reviewers, who check the changes of all others | [tiadiff](https://github.com/tiadiff) |
| Approvers, who decide that a version is released | [tiadiff](https://github.com/tiadiff) |

Everybody else proposes changes as pull requests. They get in after a review, and when the tests succeed with them.

## Privacy

This program will not transfer any information to other networked systems unless specifically requested by the user or
the person installing or operating it. In fact it cannot: LibreCodec has no code for the network. What it finds in
your files stays in the program that opens them.

## What changes on your computer

`install.cmd` tells what it is going to do, and Windows asks for permission. LibreCodec puts its files into
`C:\Program Files\LibreCodecs` and enters its decoders in the registry, where programs look for them. To remove all of
it, use *Settings > Apps*.
