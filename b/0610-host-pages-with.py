
"""Whether Explorer itself stops making thumbnails beside the other programs, and who is the reason."""
code, output = machine.run("user", r"""
. C:\Check\look.ps1
. C:\Check\explorer.ps1
FUNCTIONS
$version = (Get-ItemProperty 'HKLM:\SOFTWARE\LibreCodecs' -ErrorAction Ignore).Version
"LibreCodec: $version"
$begin = Get-Date
$own = @(Get-ChildItem C:\Check\media\previews -File | Where-Object Name -ne 'other.xml')
$pictures = @(Get-ChildItem C:\Check\media -File -Filter 'picture*')
$real = @(Get-ChildItem C:\Check\real -File)
$files = @($own.FullName) + @($real.FullName) + @($pictures.FullName)
$base = "C:\Users\$env:USERNAME\Pictures"
New-Copy $files "$base\single"
$expected = Get-Expected "$base\single"
"$($files.Count) files, $($expected.Count) with a thumbnail one by one, slowest $(($expected.Values | Measure-Object -Maximum).Maximum) ms"
foreach ($round in 1..2) {
    Close-Folders
    New-Copy $files "$base\pages-$round"
    $result = Measure-Pages "$base\pages-$round" $expected
    $times = @($result.Pages.Time | Sort-Object)
    "round $round : window $($result.Opened) ms, all $($result.Total) ms; pages $($times.Count), median $($times[[int]($times.Count / 2)]), slowest $($times[-1]) ms"
    foreach ($page in $result.Pages | Where-Object { $_.Missing.Count }) { "   page from $($page.First): missing $($page.Missing -join ', ')" }
}
Get-ShellProcesses | Format-Table | Out-String -Width 160
'Crashes:'
Get-Crashes $begin
""".replace("FUNCTIONS", '\n# Goes through a folder page by page, whatever comes, and says for each page how long it takes until all expected\n# thumbnails are there. What is expected is what Explorer makes when it is asked for a single file.\nfunction Get-Expected([string]$place) {\n    $expected = @{}\n    foreach ($file in Get-ChildItem $place -File) {\n        $watch = [Diagnostics.Stopwatch]::StartNew()\n        $status = [Look]::Thumbnail($file.FullName, 256, 8, $null)\n        if ($status -eq 0) { $expected[$file.Name] = [int]$watch.ElapsedMilliseconds }\n    }\n    $expected\n}\nfunction Measure-Pages([string]$place, $expected, [int]$page = 8, [int]$limit = 10000) {\n    $names = @(Get-ChildItem $place -File | Sort-Object Name | ForEach-Object Name)\n    $watch = [Diagnostics.Stopwatch]::StartNew()\n    $window = Open-Folder $place 256\n    $opened = $watch.ElapsedMilliseconds\n    $pages = for ($first = 0; $first -lt $names.Count; $first += $page) {\n        $group = @($names[$first..([math]::Min($first + $page, $names.Count) - 1)])\n        $item = $window.Document.Folder.ParseName($group[-1])\n        $window.Document.SelectItem($item, 0x8 + 0x10)\n        $pending = New-Object Collections.Generic.List[string] (, [string[]]@($group | Where-Object { $expected.ContainsKey($_) }))\n        $begin = $watch.ElapsedMilliseconds\n        while ($pending.Count -gt 0 -and $watch.ElapsedMilliseconds - $begin -lt $limit) {\n            foreach ($name in @($pending)) { if ([Look]::Thumbnail("$place\\$name", 256, 0x18, $null) -eq 0) { $pending.Remove($name) | Out-Null } }\n        }\n        [pscustomobject]@{ First = $group[0]; Time = $watch.ElapsedMilliseconds - $begin; Missing = @($pending) }\n    }\n    [pscustomobject]@{ Opened = $opened; Total = $watch.ElapsedMilliseconds; Pages = @($pages) }\n}\n'), 1500)
print(code, output)
