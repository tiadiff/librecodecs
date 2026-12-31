BEFORE = 'P0-programs'
AFTER = 'P3-removed'

checks = machine.checks
print(checks.must(machine.run("admin", r"""
$entry = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LibreCodecs'
"What Settings would run: $($entry.UninstallString)"
cmd.exe /d /c "$($entry.UninstallString)"
"Exit code: $LASTEXITCODE"
"Folder left: $(Test-Path 'C:\Program Files\LibreCodecs')"
"Tasks left: $(@(Get-ScheduledTask -TaskPath '\LibreCodecs\' -ErrorAction Ignore).Count)"
""")))
checks.snapshot(machine, AFTER)
def differences(before, after):
    lines, restless = checks.compare_registry(RESULTS, before, after)
    ours = [line for line in lines if any(name.lower() in line.lower() for name in checks.OUR_CLASSES) or "librecodec" in line.lower()]
    print(f"\n#### {before} -> {after}: {len(lines)} differences, {len(ours)} of them name LibreCodec; {restless} left out")
    (RESULTS / f"registry {before} to {after}.txt").write_text("\n".join(lines), "utf-8")
    for line in (ours + [line for line in lines if line not in ours])[:60]:
        print("  ", line[:260])
    for bits in (64, 32):
        changes = checks.compare_associations(RESULTS, before, after, bits)
        print(f"  {bits} bits: {len(changes)} other associations", changes[:12])
differences(BEFORE, AFTER)
