# Code signing policy

**LibreCodecs is not signed yet.** So Windows asks before it starts `install.cmd`, and *Smart App Control*, where it is
on, refuses to. A signature is planned. The rest of this page is already true without one.

## What is in a release

The archive contains `librecodecs.dll` for programs with 64 and with 32 bits, the control tool `lcctl.exe`,
`install.cmd` and the licences. Both programs are compiled from the source code in this repository and that of the
projects in [THIRD-PARTY-NOTICES.txt](../THIRD-PARTY-NOTICES.txt), which become a part of them. There are no programs
of others in the archive. The properties of each file name LibreCodecs and the version.

## Where it is built

[GitHub Actions](../.github/workflows/release.yml) builds every version from its tag, on a computer that GitHub sets up
for this purpose and deletes afterwards. It compiles the sources, runs all tests, installs LibreCodecs from the archive,
decodes a few files, and removes it again. Only then is the archive published, without passing through the hands or the
computer of anybody. GitHub certifies this. To check it for a file you have downloaded:

```powershell
gh attestation verify LibreCodecs-0.0.0.zip --repo tiadiff/librecodecs
```

## Who decides

| Role | Who |
|---|---|
| Authors, who may change the source code | [tiadiff](https://github.com/tiadiff) |
| Reviewers, who check the changes of all others | [tiadiff](https://github.com/tiadiff) |
| Approvers, who decide that a version is released | [tiadiff](https://github.com/tiadiff) |

Everybody else proposes changes as pull requests. They get in after a review, and when the tests succeed with them.

## Privacy

This program will not transfer any information to other networked systems unless specifically requested by the user or
the person installing or operating it. In fact it cannot: LibreCodecs has no code for the network. What it finds in
your files stays in the program that opens them.

## What changes on your computer

`install.cmd` tells what it is going to do, and Windows asks for permission. LibreCodecs puts its files into
`C:\Program Files\LibreCodecs` and enters its decoders in the registry, where programs look for them. To remove all of
it, use *Settings > Apps*.
