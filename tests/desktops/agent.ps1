# Runs in the virtual machine, once with the rights of an administrator and once as Explorer runs: asks the computer
# around it for a script, runs it in a PowerShell of its own, and sends back what it has written.
param([Parameter(Mandatory)][ValidateSet('admin', 'user')][string]$Role)

$ErrorActionPreference = 'Stop'
$server = 'http://10.0.2.2:8000'
$folder = "C:\Check\$Role"
New-Item $folder -ItemType Directory -Force | Out-Null
$since = [int64]((Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToUniversalTime() - [datetime]'1970-01-01').TotalSeconds
$web = New-Object Net.WebClient
$web.Proxy = $null
$web.Encoding = [Text.Encoding]::UTF8

function Send([string]$address, [byte[]]$data) {
    for ($attempt = 0; $attempt -lt 20; ++$attempt) {
        try {
            $web.UploadData("$server/$address", 'POST', $data) | Out-Null
            return
        } catch {
            Start-Sleep 1
        }
    }
}

while ($true) {
    try {
        $answer = $web.DownloadString("$server/next?role=$Role&since=$since")
    } catch {
        Start-Sleep 2
        continue
    }
    if (-not $answer) { continue }
    $job = $answer | ConvertFrom-Json
    $script = Join-Path $folder "$($job.id).ps1"
    $log = Join-Path $folder "$($job.id).log"
    [IO.File]::WriteAllText($script, $job.script, (New-Object Text.UTF8Encoding $true))
    $system = if ($job.bits -eq 32) { 'SysWOW64' } else { 'System32' }
    $shell = "$env:SystemRoot\$system\WindowsPowerShell\v1.0\powershell.exe"
    $start = New-Object Diagnostics.ProcessStartInfo 'cmd.exe'
    $start.Arguments = "/d /c `"`"$shell`" -NoProfile -ExecutionPolicy Bypass -File `"$script`" > `"$log`" 2>&1`""
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $process = [Diagnostics.Process]::Start($start)
    # One unresponsive shell extension must not keep all later tests waiting for the same agent.
    $elapsed = [Diagnostics.Stopwatch]::StartNew()
    $sent = 0
    $code = 124
    do {
        $ended = $process.WaitForExit(700)
        if (Test-Path -LiteralPath $log) {
            $stream = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
            try {
                if ($stream.Length -gt $sent) {
                    $stream.Position = $sent
                    $data = New-Object byte[] ($stream.Length - $sent)
                    $count = $stream.Read($data, 0, $data.Length)
                    $sent += $count
                    if ($count -lt $data.Length) { [Array]::Resize([ref]$data, $count) }
                    Send "output?id=$($job.id)" $data
                }
            } finally {
                $stream.Dispose()
            }
        }
        if ($ended) {
            $code = $process.ExitCode
        } elseif ($elapsed.Elapsed.TotalSeconds -ge ($job.limit - 5)) {
            taskkill.exe /t /f /pid $process.Id | Out-Null
            break
        }
    } until ($ended)
    Send "done?id=$($job.id)&code=$code" (New-Object byte[] 0)
}
