STAGE = 'P2-0.16.0'
(SHARE / "explorer.ps1").write_text('# Opens folders in Explorer and measures how long it takes until their thumbnails are there. Needs look.ps1.\nAdd-Type -Namespace Desk -Name Window -MemberDefinition @\'\n[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr window, int how);\n[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);\n[DllImport("user32.dll")] public static extern bool IsHungAppWindow(IntPtr window);\n[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr window, System.Text.StringBuilder text, int size);\n[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();\n\'@\n\n# Explorer knows a thumbnail by the place and the time of its file. A copy with another time is new to it.\nfunction New-Copy([string[]]$files, [string]$target) {\n    Remove-Item -LiteralPath $target -Recurse -Force -ErrorAction Ignore\n    New-Item $target -ItemType Directory -Force | Out-Null\n    $time = Get-Date\n    foreach ($file in $files) {\n        $copy = Join-Path $target (Split-Path $file -Leaf)\n        [IO.File]::Copy($file, $copy, $true)\n        [IO.File]::SetAttributes($copy, \'Normal\')\n        [IO.File]::SetLastWriteTime($copy, $time.AddSeconds(-(Get-Random -Maximum 5000000)))\n    }\n}\n\nfunction Get-FolderWindow([string]$path) {\n    $shell = New-Object -ComObject Shell.Application\n    foreach ($window in @($shell.Windows())) {\n        try {\n            if ($window.Document.Folder.Self.Path -eq $path) { return $window }\n        } catch { }\n    }\n}\n\nfunction Open-Folder([string]$path, [int]$size = 256) {\n    $window = Get-FolderWindow $path\n    if (-not $window) {\n        Start-Process explorer.exe "`"$path`""\n        $limit = (Get-Date).AddSeconds(60)\n        while (-not ($window = Get-FolderWindow $path)) {\n            if ((Get-Date) -gt $limit) { throw "Explorer does not open $path." }\n            Start-Sleep -Milliseconds 30\n        }\n    }\n    [Desk.Window]::ShowWindow([IntPtr]$window.HWND, 3) | Out-Null\n    [Desk.Window]::SetForegroundWindow([IntPtr]$window.HWND) | Out-Null\n    $window.Document.CurrentViewMode = 1\n    $window.Document.IconSize = $size\n    $window\n}\n\nfunction Close-Folders {\n    $shell = New-Object -ComObject Shell.Application\n    foreach ($window in @($shell.Windows())) { try { $window.Quit() } catch { } }\n    Start-Sleep -Milliseconds 700\n}\n\n# The processes that make thumbnails for Explorer, and Explorer itself.\nfunction Get-ShellProcesses {\n    Get-CimInstance Win32_Process -Filter "Name = \'dllhost.exe\' or Name = \'explorer.exe\'" | ForEach-Object {\n        $process = Get-Process -Id $_.ProcessId -ErrorAction Ignore\n        if ($process) {\n            $modules = try { $process.Modules.ModuleName } catch { @() }\n            [pscustomobject]@{\n                Name = $_.Name\n                Id = $_.ProcessId\n                Handles = $process.HandleCount\n                PrivateMiB = [math]::Round($process.PrivateMemorySize64 / 1MB, 1)\n                PeakMiB = [math]::Round($process.PeakPagedMemorySize64 / 1MB, 1)\n                Ours = $modules -contains \'librecodecs.dll\'\n                Command = "$($_.CommandLine)" -replace \'.*Processid:\', \'\'\n            }\n        }\n    }\n}\n\n# Looks into the memory of Explorer for the thumbnail of every expected file, without asking for one to be made. As\n# soon as those that can be seen are there, it goes on to the next rows, like somebody who looks through the folder.\n# Besides the time since the folder was opened, it notes how long a file has been in sight without a picture.\nfunction Measure-Folder([string]$path, [string[]]$expected, [int]$size = 256, [int]$quiet = 20000) {\n    $watch = [Diagnostics.Stopwatch]::StartNew()\n    $window = Open-Folder $path $size\n    $handle = [IntPtr]$window.HWND\n    $opened = $watch.ElapsedMilliseconds\n    $pending = New-Object Collections.Generic.List[string] (, [string[]]$expected)\n    $times = [ordered]@{}\n    $delays = [ordered]@{}\n    $answers = New-Object Collections.Generic.List[double]\n    $hung = 0\n    $steps = 0\n    $first = $null\n    $last = $watch.ElapsedMilliseconds\n    $moved = $opened\n    while ($pending.Count -gt 0 -and $watch.ElapsedMilliseconds - $last -lt $quiet) {\n        $answer = [Look]::Ping($handle, 5000)\n        if ($answer -lt 0) { ++$hung } else { $answers.Add($answer) }\n        foreach ($name in @($pending)) {\n            if ([Look]::Thumbnail("$path\\$name", $size, 0x18, $null) -eq 0) {\n                $last = $watch.ElapsedMilliseconds\n                $times[$name] = $last\n                $delays[$name] = $last - $moved\n                $pending.Remove($name) | Out-Null\n            }\n        }\n        $now = $watch.ElapsedMilliseconds\n        if ($pending.Count -gt 0 -and $now - $last -gt 250 -and $now - $moved -gt 300) {\n            if ($null -eq $first) { $first = $last }\n            $item = $window.Document.Folder.ParseName($pending[[math]::Min(7, $pending.Count - 1)])\n            if ($item) { $window.Document.SelectItem($item, 0x8 + 0x10) }\n            $moved = $watch.ElapsedMilliseconds\n            ++$steps\n        }\n    }\n    $ordered = @($answers | Sort-Object)\n    [pscustomobject]@{\n        Opened = $opened\n        First = if ($null -eq $first) { $last } else { $first }\n        Total = $last\n        Steps = $steps\n        Shown = $times.Count\n        Missing = @($pending)\n        Times = $times\n        Delays = $delays\n        Hung = $hung\n        AnswerMedian = if ($ordered.Count) { [math]::Round($ordered[[int][math]::Floor($ordered.Count / 2)], 1) } else { $null }\n        AnswerMax = if ($ordered.Count) { [math]::Round($ordered[-1], 1) } else { $null }\n    }\n}\n\n# What has gone wrong in Windows since a time: programs that have crashed or do not answer.\nfunction Get-Crashes([datetime]$since) {\n    Get-WinEvent -FilterHashtable @{ LogName = \'Application\'; ProviderName = \'Application Error\', \'Application Hang\'; StartTime = $since } -ErrorAction Ignore |\n        ForEach-Object { "$($_.TimeCreated.ToString(\'HH:mm:ss\')) $($_.ProviderName): $(($_.Message -split "`n")[0..3] -join \' | \')" }\n}\n', "utf-8")
machine.checks.must(machine.run("admin", "Get-Shared 'explorer.ps1' 'C:\\Check\\explorer.ps1'"))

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
        Times = $result.Times; Delays = $result.Delays; First = $result.First; Steps = $result.Steps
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
    delays = sorted(entry["Delays"].values()) if entry["Delays"] else [0]
    print(f"pass {entry['Pass']:2} {'new  ' if entry['New'] else 'known'} shown {entry['Shown']:3} total {entry['Total'] / 1000:6.1f} s,"
          f" first page {entry['First'] / 1000:.1f} s (window {entry['Opened'] / 1000:.1f}); in sight without picture: median"
          f" {statistics.median(delays):.0f}, p95 {delays[int(len(delays) * 0.95)]}, max {delays[-1]} ms; window answers in {entry['AnswerMedian']} ms, at most"
          f" {entry['AnswerMax']} ms, hung {entry['Hung']}; provider {entry['ProviderId']} {entry['ProviderMiB']} MiB"
          f" peak {entry['ProviderPeakMiB']} handles {entry['ProviderHandles']}; Explorer {entry['ExplorerId']} {entry['ExplorerMiB']} MiB"
          f" {entry['ExplorerHandles']} handles; missing {entry['Missing']}")
entry = data["Next"]
print(f"after leaving a folder early: {entry['Shown']} shown in {entry['Total'] / 1000:.1f} s, missing {entry['Missing']}")
