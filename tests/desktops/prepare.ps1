# The first thing that runs after Windows has been installed in the virtual machine: starts the two agents, now and
# whenever the user signs in, and keeps Windows from sleeping or restarting in between.
$ErrorActionPreference = 'Continue'
New-Item 'C:\Check' -ItemType Directory -Force | Out-Null
Start-Transcript 'C:\Check\prepare.log'
Copy-Item (Join-Path $PSScriptRoot 'agent.ps1') 'C:\Check\agent.ps1' -Force
Set-ItemProperty 'C:\Check\agent.ps1' IsReadOnly $false

powercfg.exe /hibernate off
foreach ($timeout in 'monitor-timeout-ac', 'standby-timeout-ac', 'disk-timeout-ac') { powercfg.exe /change $timeout 0 }
$settings = @(
    @('HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate\AU', 'NoAutoUpdate', 1),
    @('HKLM\SOFTWARE\Policies\Microsoft\Windows\OOBE', 'DisablePrivacyExperience', 1),
    @('HKLM\SOFTWARE\Policies\Microsoft\Windows\CloudContent', 'DisableWindowsConsumerFeatures', 1),
    @('HKLM\SOFTWARE\Policies\Microsoft\Edge', 'HideFirstRunExperience', 1),
    @('HKCU\Software\Microsoft\Windows\CurrentVersion\UserProfileEngagement', 'ScoobeSystemSettingEnabled', 0)
)
foreach ($setting in $settings) { reg.exe add $setting[0] /v $setting[1] /t REG_DWORD /d $setting[2] /f }

# Otherwise Windows asks beside the desktop whether others may find this computer, and takes the keyboard.
reg.exe add 'HKLM\SYSTEM\CurrentControlSet\Control\Network\NewNetworkWindowOff' /f

# Under the headless host there is no window that could cover something, on Windows 11 neither.
$user = "$env:COMPUTERNAME\$env:USERNAME"
foreach ($role in 'admin', 'user') {
    $command = "--headless powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\Check\agent.ps1 -Role $role"
    $level = if ($role -eq 'admin') { 'Highest' } else { 'Limited' }
    $task = @{
        TaskName = "Check $role"
        Action = New-ScheduledTaskAction -Execute 'conhost.exe' -Argument $command
        Trigger = New-ScheduledTaskTrigger -AtLogOn -User $user
        Principal = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel $level
        Settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit 0
    }
    Register-ScheduledTask @task -Force
    Start-ScheduledTask -TaskName $task.TaskName
}
Stop-Transcript
