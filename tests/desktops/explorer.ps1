# Opens folders in Explorer and measures how long it takes until their thumbnails are there. Needs look.ps1.
Add-Type -Namespace Desk -Name Window -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr window, int how);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
[DllImport("user32.dll")] public static extern bool IsHungAppWindow(IntPtr window);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr window, System.Text.StringBuilder text, int size);
[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
'@

# Explorer knows a thumbnail by the place and the time of its file. A copy with another time is new to it.
function New-Copy([string[]]$files, [string]$target) {
    Remove-Item -LiteralPath $target -Recurse -Force -ErrorAction Ignore
    New-Item $target -ItemType Directory -Force | Out-Null
    $time = Get-Date
    foreach ($file in $files) {
        $copy = Join-Path $target (Split-Path $file -Leaf)
        [IO.File]::Copy($file, $copy, $true)
        [IO.File]::SetAttributes($copy, 'Normal')
        [IO.File]::SetLastWriteTime($copy, $time.AddSeconds(-(Get-Random -Maximum 5000000)))
    }
}

function Get-FolderWindow([string]$path) {
    $shell = New-Object -ComObject Shell.Application
    foreach ($window in @($shell.Windows())) {
        try {
            if ($window.Document.Folder.Self.Path -eq $path) { return $window }
        } catch { }
    }
}

function Open-Folder([string]$path, [int]$size = 256) {
    $window = Get-FolderWindow $path
    if (-not $window) {
        Start-Process explorer.exe "`"$path`""
        $limit = (Get-Date).AddSeconds(60)
        while (-not ($window = Get-FolderWindow $path)) {
            if ((Get-Date) -gt $limit) { throw "Explorer does not open $path." }
            Start-Sleep -Milliseconds 30
        }
    }
    [Desk.Window]::ShowWindow([IntPtr]$window.HWND, 3) | Out-Null
    [Desk.Window]::SetForegroundWindow([IntPtr]$window.HWND) | Out-Null
    $window.Document.CurrentViewMode = 1
    $window.Document.IconSize = $size
    $window
}

function Close-Folders {
    $shell = New-Object -ComObject Shell.Application
    foreach ($window in @($shell.Windows())) { try { $window.Quit() } catch { } }
    Start-Sleep -Milliseconds 700
}

# The processes that make thumbnails for Explorer, and Explorer itself.
function Get-ShellProcesses {
    Get-CimInstance Win32_Process -Filter "Name = 'dllhost.exe' or Name = 'explorer.exe'" | ForEach-Object {
        $process = Get-Process -Id $_.ProcessId -ErrorAction Ignore
        if ($process) {
            $modules = try { $process.Modules.ModuleName } catch { @() }
            [pscustomobject]@{
                Name = $_.Name
                Id = $_.ProcessId
                Handles = $process.HandleCount
                PrivateMiB = [math]::Round($process.PrivateMemorySize64 / 1MB, 1)
                PeakMiB = [math]::Round($process.PeakPagedMemorySize64 / 1MB, 1)
                Ours = $modules -contains 'librecodecs.dll'
                Command = "$($_.CommandLine)" -replace '.*Processid:', ''
            }
        }
    }
}

# What the shell can draw one file at a time, in a different directory. Never request extraction in the timed loop.
function Get-Expected([string]$place) {
    $expected = @{}
    foreach ($file in Get-ChildItem $place -File) {
        if ([Look]::Thumbnail($file.FullName, 256, 8, $null) -eq 0) { $expected[$file.Name] = $true }
    }
    $expected
}

# Scroll to the last file of every group and ask the cache for the files in view. Include the wait for the very first
# page. A slow or missing thumbnail must not keep the rest of the folder out of the measurements.
function Measure-Pages([string]$place, $expected, [int]$page = 8, [int]$limit = 10000) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $window = Open-Folder $place 256
    $handle = [IntPtr]$window.HWND
    $opened = $watch.ElapsedMilliseconds
    $names = @(Get-ChildItem $place -File | Sort-Object Name | ForEach-Object Name)
    $hung = 0
    $answer = 0.0
    $pages = for ($first = 0; $first -lt $names.Count; $first += $page) {
        $group = @($names[$first..([math]::Min($first + $page, $names.Count) - 1)])
        $pending = New-Object Collections.Generic.List[string]
        foreach ($name in $group) {
            if ($expected.ContainsKey($name)) { $pending.Add($name) }
        }
        $begin = $watch.ElapsedMilliseconds
        $item = $window.Document.Folder.ParseName($group[-1])
        if ($item) { $window.Document.SelectItem($item, 0x8 + 0x10) }
        $moved = $begin
        do {
            $ping = [Look]::Ping($handle, 5000)
            if ($ping -lt 0) { ++$hung } else { $answer = [math]::Max($answer, [double]$ping) }
            foreach ($name in @($pending)) {
                if ([Look]::Thumbnail("$place\$name", 256, 0x18, $null) -eq 0) {
                    $pending.Remove($name) | Out-Null
                }
            }
            if ($pending.Count -and $watch.ElapsedMilliseconds - $moved -gt 500) {
                # Names sorted by the shell (including numbers) need not be in the order PowerShell puts them in.
                $item = $window.Document.Folder.ParseName($pending[0])
                if ($item) { $window.Document.SelectItem($item, 0x8 + 0x10) }
                $moved = $watch.ElapsedMilliseconds
            }
        } while ($pending.Count -and $watch.ElapsedMilliseconds - $begin -lt $limit)
        [pscustomobject]@{ First = $group[0]; Time = $watch.ElapsedMilliseconds - $begin; Missing = @($pending) }
    }
    [pscustomobject]@{
        Opened = $opened
        Total = $watch.ElapsedMilliseconds
        Pages = @($pages)
        Hung = $hung
        Answer = [math]::Round($answer, 1)
    }
}

# What has gone wrong in Windows since a time: programs that have crashed or do not answer.
function Get-Crashes([datetime]$since) {
    Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'Application Error', 'Application Hang'; StartTime = $since } -ErrorAction Ignore |
        ForEach-Object { "$($_.TimeCreated.ToString('HH:mm:ss')) $($_.ProviderName): $(($_.Message -split "`n")[0..3] -join ' | ')" }
}
