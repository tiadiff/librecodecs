
checks = machine.checks
print(checks.must(machine.run("admin", r"""
$dist = 'C:\Check\0.16.0'
. C:\Check\support\update_test.ps1
$version = '0.16.0'
$name = "$archivePrefix$version.zip"
$target = Join-Path $work $version
New-Item $target -ItemType Directory -Force | Out-Null
Get-Shared "release/$name" (Join-Path $target $name)
Get-Shared 'release/SHA256SUMS.txt' (Join-Path $target 'SHA256SUMS.txt')
"Before: $(Get-InstalledVersion)"
$job = Start-Server $version
try {
    & $tool update --check --from $address
    $watch = [Diagnostics.Stopwatch]::StartNew()
    "Result of the scheduled update: $(Invoke-Update $address) after $([int]$watch.Elapsed.TotalSeconds) s"
    Receive-Job $job
} finally {
    Stop-Job $job
    Remove-Job $job -Force
    Remove-Item $work -Recurse -Force
}
$limit = (Get-Date).AddMinutes(3)
while ((Get-ItemProperty $userKey -ErrorAction Ignore).Approved -cne $version -and (Get-Date) -lt $limit) { Start-Sleep 1 }
"After: $(Get-InstalledVersion); for the user: $((Get-ItemProperty $userKey -ErrorAction Ignore).Approved)"
Assert-Tasks
foreach ($file in 'lcctl.exe', 'librecodecs.dll', 'x86\librecodecs.dll') {
    $same = (Get-FileHash (Join-Path $programFolder $file)).Hash -eq (Get-FileHash (Join-Path $dist $file)).Hash
    "$file is the one of the archive: $same"
}
""", 1200)))
print(checks.must(machine.run("user", r"""
& 'C:\Program Files\LibreCodecs\lcctl.exe' version
& 'C:\Program Files\LibreCodecs\lcctl.exe' status
""")))
checks.snapshot(machine, "A2-0.16.0")
