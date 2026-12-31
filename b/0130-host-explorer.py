STAGE = 'B1-0.16.0'

"""Ten passes over 100 files in Explorer itself, new to it and known to it in turns, and a folder that is left early."""
import json, statistics
checks = machine.checks
output = checks.must(machine.run("user", r"""
. C:\Check\look.ps1
. C:\Check\explorer.ps1
$begin = Get-Date
$own = @(Get-ChildItem C:\Check\media\previews -File | Where-Object Name -ne 'other.xml')
$real = @(Get-ChildItem C:\Check\real -File)
$files = @($own.FullName) + @($real | Select-Object -First (100 - $own.Count) | ForEach-Object FullName)
$rest = @($real | Select-Object -Skip (100 - $own.Count) | ForEach-Object FullName)
"$($files.Count) files, then $($rest.Count) others"
$base = "C:\Users\$env:USERNAME\Pictures"
$passes = foreach ($pass in 1..10) {
    $place = "$base\pass-$([int][math]::Ceiling($pass / 2))"
    if ($pass % 2) { New-Copy $files $place }
    $names = @(Get-ChildItem $place -File | Sort-Object Name | ForEach-Object Name)
    $result = Measure-Folder $place $names 256
    $processes = @(Get-ShellProcesses)
    $ours = $processes | Where-Object { $_.Name -eq 'dllhost.exe' -and $_.Ours } | Select-Object -First 1
    $explorer = $processes | Where-Object Name -eq 'explorer.exe' | Sort-Object Handles | Select-Object -Last 1
    Close-Folders
    [pscustomobject]@{
        Pass = $pass; New = [bool]($pass % 2); Opened = $result.Opened; Total = $result.Total; Shown = $result.Shown
        Missing = $result.Missing; Hung = $result.Hung; AnswerMedian = $result.AnswerMedian; AnswerMax = $result.AnswerMax
        Times = $result.Times
        ProviderId = $ours.Id; ProviderHandles = $ours.Handles; ProviderMiB = $ours.PrivateMiB; ProviderPeakMiB = $ours.PeakMiB
        ExplorerId = $explorer.Id; ExplorerHandles = $explorer.Handles; ExplorerMiB = $explorer.PrivateMiB
    }
}
# Somebody opens a folder, sees that it is the wrong one, and goes to another one after a second.
New-Copy $files "$base\left early"
New-Copy $rest "$base\next"
$window = Open-Folder "$base\left early" 256
Start-Sleep -Milliseconds 1000
$watch = [Diagnostics.Stopwatch]::StartNew()
$window.Navigate("$base\next")
$names = @(Get-ChildItem "$base\next" -File | ForEach-Object Name)
$next = Measure-Folder "$base\next" $names 256
Close-Folders
$file = 'C:\Check\user\explorer.json'
$text = ConvertTo-Json ([pscustomobject]@{ Passes = @($passes); Next = $next; Crashes = @(Get-Crashes $begin) }) -Depth 5 -Compress
[IO.File]::WriteAllText($file, $text, (New-Object Text.UTF8Encoding $false))
Send-Result $file "$StageName/explorer.json"
'Crashes:'
Get-Crashes $begin
""".replace("$StageName", STAGE), 1700))
print(output)
data = json.loads((RESULTS / STAGE / "explorer.json").read_text("utf-8-sig"))
for entry in data["Passes"]:
    times = sorted(entry["Times"].values()) if entry["Times"] else []
    print(f"pass {entry['Pass']:2} {'new  ' if entry['New'] else 'known'} shown {entry['Shown']:3} total {entry['Total'] / 1000:6.1f} s,"
          f" median {statistics.median(times) / 1000 if times else 0:5.1f} s; window answers in {entry['AnswerMedian']} ms, at most"
          f" {entry['AnswerMax']} ms, hung {entry['Hung']}; provider {entry['ProviderId']} {entry['ProviderMiB']} MiB"
          f" peak {entry['ProviderPeakMiB']} handles {entry['ProviderHandles']}; Explorer {entry['ExplorerId']} {entry['ExplorerMiB']} MiB"
          f" {entry['ExplorerHandles']} handles; missing {entry['Missing']}")
entry = data["Next"]
print(f"after leaving a folder early: {entry['Shown']} shown in {entry['Total'] / 1000:.1f} s, missing {entry['Missing']}")
