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

# Looks into the memory of Explorer for the thumbnail of every expected file, without asking for one to be made. As
# soon as those that can be seen are there, it goes on to the next rows, like somebody who looks through the folder.
# Besides the time since the folder was opened, it notes how long a file has been in sight without a picture.
function Measure-Folder([string]$path, [string[]]$expected, [int]$size = 256, [int]$quiet = 20000) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $window = Open-Folder $path $size
    $handle = [IntPtr]$window.HWND
    $opened = $watch.ElapsedMilliseconds
    $pending = New-Object Collections.Generic.List[string] (, [string[]]$expected)
    $times = [ordered]@{}
    $delays = [ordered]@{}
    $answers = New-Object Collections.Generic.List[double]
    $hung = 0
    $steps = 0
    $first = $null
    $last = $watch.ElapsedMilliseconds
    $moved = $opened
    while ($pending.Count -gt 0 -and $watch.ElapsedMilliseconds - $last -lt $quiet) {
        $answer = [Look]::Ping($handle, 5000)
        if ($answer -lt 0) { ++$hung } else { $answers.Add($answer) }
        foreach ($name in @($pending)) {
            if ([Look]::Thumbnail("$path\$name", $size, 0x18, $null) -eq 0) {
                $last = $watch.ElapsedMilliseconds
                $times[$name] = $last
                $delays[$name] = $last - $moved
                $pending.Remove($name) | Out-Null
            }
        }
        $now = $watch.ElapsedMilliseconds
        if ($pending.Count -gt 0 -and $now - $last -gt 250 -and $now - $moved -gt 300) {
            if ($null -eq $first) { $first = $last }
            $item = $window.Document.Folder.ParseName($pending[[math]::Min(7, $pending.Count - 1)])
            if ($item) { $window.Document.SelectItem($item, 0x8 + 0x10) }
            $moved = $watch.ElapsedMilliseconds
            ++$steps
        }
    }
    $ordered = @($answers | Sort-Object)
    [pscustomobject]@{
        Opened = $opened
        First = if ($null -eq $first) { $last } else { $first }
        Total = $last
        Steps = $steps
        Shown = $times.Count
        Missing = @($pending)
        Times = $times
        Delays = $delays
        Hung = $hung
        AnswerMedian = if ($ordered.Count) { [math]::Round($ordered[[int][math]::Floor($ordered.Count / 2)], 1) } else { $null }
        AnswerMax = if ($ordered.Count) { [math]::Round($ordered[-1], 1) } else { $null }
    }
}

# What has gone wrong in Windows since a time: programs that have crashed or do not answer.
function Get-Crashes([datetime]$since) {
    Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'Application Error', 'Application Hang'; StartTime = $since } -ErrorAction Ignore |
        ForEach-Object { "$($_.TimeCreated.ToString('HH:mm:ss')) $($_.ProviderName): $(($_.Message -split "`n")[0..3] -join ' | ')" }
}
