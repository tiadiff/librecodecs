
# Which Windows this is, and what is on it.
$version = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
"$($version.ProductName) $($version.DisplayVersion) $($version.CurrentBuild).$($version.UBR) $($version.EditionID)"
Get-CimInstance Win32_OperatingSystem | Format-List Caption, Version, OSArchitecture, MUILanguages, InstallDate | Out-String
"Memory: $([math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB, 1)) GB; processor: $((Get-CimInstance Win32_Processor).Name)"
"User: $env:USERNAME; elevated: $(([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole('Administrators'))"
"UAC: $((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System').EnableLUA) prompt $((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System').ConsentPromptBehaviorAdmin)"
Get-MpComputerStatus | Format-List AMRunningMode, RealTimeProtectionEnabled, AntivirusSignatureVersion, AntivirusSignatureLastUpdated | Out-String
'Store apps:'
Get-AppxPackage | Where-Object { -not $_.IsFramework } | Sort-Object Name | ForEach-Object { "  $($_.Name) $($_.Version)" }
'Choices of the user:'
foreach ($extension in '.mp4', '.mkv', '.flac', '.avi', '.tif', '.svg', '.heic', '.jpg', '.png', '.docx', '.pdf', '.xml', '.dng') {
    $choice = Get-ItemProperty "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$extension\UserChoice" -ErrorAction Ignore
    "  $extension $($choice.ProgId) $($choice.Hash)"
}
New-Item C:\Check -ItemType Directory -Force | Out-Null
Get-Shared 'look.ps1' 'C:\Check\look.ps1'
Get-Shared 'extensions.txt' 'C:\Check\extensions.txt'
foreach ($name in 'media', 'real') {
    Get-Shared "$name.zip" "C:\Check\$name.zip"
    Expand-Archive "C:\Check\$name.zip" "C:\Check\$name" -Force
}
Get-Shared 'support/update_test.ps1' 'C:\Check\support\update_test.ps1'
"Files: $((Get-ChildItem C:\Check\media, C:\Check\real -Recurse -File).Count)"
if (Test-Path "$env:SystemRoot\Temp\choices.log") { Get-Content "$env:SystemRoot\Temp\choices.log" }
