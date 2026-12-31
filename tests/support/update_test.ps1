# Shared by the two update tests on disposable build machines. No change to Windows on import.

$programFolder = Join-Path $env:ProgramFiles 'LibreCodecs'
$tool = Join-Path $programFolder 'lcctl.exe'
$listEntry = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LibreCodecs'
$productKey = 'HKLM:\SOFTWARE\LibreCodecs'
$userKey = 'HKCU:\Software\LibreCodecs'
$archivePrefix = 'HEVC-HEIC-and-More-LibreCodec-'
$tasks = @{ TaskPath = '\LibreCodecs\' }
$updateTask = $tasks + @{ TaskName = 'Update' }
$work = Join-Path ([IO.Path]::GetTempPath()) "librecodec-updates-$([guid]::NewGuid())"
$port = 8917
$address = "http://localhost:$port/releases/latest"

function Assert-Success([string]$step) {
    if ($LASTEXITCODE -ne 0) { throw "$step failed with exit code $LASTEXITCODE." }
}

function Assert-Equal($actual, $expected, [string]$what) {
    if ("$actual" -cne "$expected") { throw "$what is '$actual' instead of '$expected'." }
    Write-Host "$what`: $actual"
}

function Get-InstalledVersion { (Get-ItemProperty $productKey).Version }

# Like GitHub, redirect the page and each download. Only serve the two known files on loopback.
function Start-Server([string]$latest) {
    $job = Start-Job -ArgumentList $latest, $work, $port, $archivePrefix {
        param($latest, $work, $port, $prefix)
        $ErrorActionPreference = 'Stop'
        $listener = New-Object Net.HttpListener
        $listener.Prefixes.Add("http://localhost:$port/")
        $archive = "$prefix$latest.zip"
        try {
            $listener.Start()
            Write-Output 'Ready'
            while ($true) {
                # GetContext() would block Stop-Job when there is no more traffic.
                $request = $listener.GetContextAsync()
                $deadline = (Get-Date).AddMinutes(15)
                while (-not $request.Wait(200)) {
                    if ((Get-Date) -gt $deadline) { throw 'The test server has been idle for too long.' }
                }
                $context = $request.GetAwaiter().GetResult()
                $path = $context.Request.Url.AbsolutePath
                $response = $context.Response
                Write-Output "$($context.Request.HttpMethod) $path"
                try {
                    if ($path -eq '/releases/latest') {
                        $response.Redirect("http://localhost:$port/releases/tag/v$latest")
                    } elseif ($path -eq "/releases/tag/v$latest") {
                        $response.ContentLength64 = 0
                    } elseif ($path -in "/releases/download/v$latest/$archive", "/releases/download/v$latest/SHA256SUMS.txt") {
                        $name = $path.Split('/')[-1]
                        $response.Redirect("http://localhost:$port/files/$latest/$name")
                    } elseif ($path -in "/files/$latest/$archive", "/files/$latest/SHA256SUMS.txt") {
                        $file = Join-Path $work "$latest\$($path.Split('/')[-1])"
                        if (Test-Path -LiteralPath $file -PathType Leaf) {
                            $content = [IO.File]::ReadAllBytes($file)
                            $response.ContentLength64 = $content.Length
                            if ($context.Request.HttpMethod -ne 'HEAD') {
                                $response.OutputStream.Write($content, 0, $content.Length)
                            }
                        } else {
                            $response.StatusCode = 404
                        }
                    } else {
                        $response.StatusCode = 404
                    }
                } finally {
                    $response.Close()
                }
            }
        } finally {
            $listener.Close()
        }
    }
    # A scheduled update waits two minutes if it reaches the server too early.
    $limit = (Get-Date).AddSeconds(45)
    try {
        while ((Receive-Job $job -Keep) -notcontains 'Ready') {
            if ($job.State -notin 'Running', 'NotStarted') { throw 'The test server has stopped.' }
            if ((Get-Date) -gt $limit) { throw 'The test server did not start.' }
            Start-Sleep -Milliseconds 100
        }
        return $job
    } catch {
        Remove-Job $job -Force -ErrorAction SilentlyContinue
        throw
    }
}

# Starts the task as Windows does it every day, and waits for its end. Returns the exit code, if Windows still knows
# it: a new version replaces the task.
function Invoke-Update([string]$testSource) {
    if ($testSource) {
        $action = New-ScheduledTaskAction -Execute $tool -Argument "update --scheduled --from $testSource"
        Set-ScheduledTask @updateTask -Action $action | Out-Null
    }
    Start-ScheduledTask @updateTask
    $limit = (Get-Date).AddMinutes(15)
    do {
        Start-Sleep 2
        if ((Get-Date) -gt $limit) { throw 'The update does not end.' }
    } while ((Get-ScheduledTask @updateTask).State -eq 'Running' -or (Get-Process lcctl -ErrorAction Ignore))
    '0x{0:X8}' -f (Get-ScheduledTaskInfo @updateTask).LastTaskResult
}

function Assert-Tasks([string]$state = 'Ready') {
    $update = Get-ScheduledTask @updateTask
    Assert-Equal $update.Principal.UserId 'SYSTEM' 'The user of the update'
    Assert-Equal $update.Actions[0].Execute $tool 'The program of the update'
    Assert-Equal $update.Actions[0].Arguments 'update --scheduled' 'Its arguments'
    Assert-Equal $update.State $state 'Its state'
    $setup = Get-ScheduledTask @tasks -TaskName 'User setup'
    Assert-Equal $setup.Actions[0].ClassId '{5108C288-9CE2-443C-A2A3-A792325D36C1}' 'The class for the users'
    Assert-Equal $setup.Principal.RunLevel 'Limited' 'Its rights'
}

# The first exception is more useful than another one from the cleanup. In particular, record
# which copy of the control program still exists even if that program can no longer be run.
function Show-UpdateFailure($failure) {
    Write-Warning "First failure: $($failure.Exception.Message) $($failure.InvocationInfo.PositionMessage)"
    foreach ($file in (Join-Path $dist 'lcctl.exe'), $tool) {
        if (Test-Path -LiteralPath $file -PathType Leaf -ErrorAction SilentlyContinue) {
            $hash = (Get-FileHash -LiteralPath $file -ErrorAction SilentlyContinue).Hash
            Write-Host "Present: $file ($hash)"
        } else {
            Write-Warning "Missing: $file"
        }
    }
    if ($server) { Receive-Job $server -ErrorAction Continue | Out-Host }
    Get-ScheduledTask @tasks -ErrorAction Ignore | Get-ScheduledTaskInfo | Format-List | Out-Host
}

function Stop-UpdateTest($failure, [bool]$removeInstallation) {
    if ($server) {
        Stop-Job $server -ErrorAction Continue
        Remove-Job $server -Force -ErrorAction Continue
    }
    try {
        if ($removeInstallation) {
            & (Join-Path $dist 'lcctl.exe') uninstall --all-users
            Assert-Success 'The removal'
        }
    } catch {
        if (-not $failure) { throw }
        Write-Warning "The cleanup has also failed: $($_.Exception.Message)"
    } finally {
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction Continue
    }
}

function Assert-Removed {
    $left = @(
        Get-Item $programFolder, $listEntry, $productKey, $userKey -ErrorAction Ignore
        Get-ScheduledTask @tasks -ErrorAction Ignore
        Get-Item "$env:SystemRoot\System32\Tasks\LibreCodecs" -ErrorAction Ignore
    )
    if ($left) { throw "Still there: $($left -join ', ')" }
}
