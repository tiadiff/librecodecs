
"""Which of our entries makes the players slow: take one away after the other, and measure."""
print(machine.run("admin", r"""
& 'C:\Check\0.16.0\lcctl.exe' install --all-users | Out-Null
"Exit code: $LASTEXITCODE"
""")[1])
print(machine.run("user", r"""
& 'C:\Program Files\LibreCodecs\lcctl.exe' install | Out-Null
$classes = 'HKCU\Software\Classes\MediaFoundation'
foreach ($list in 'MediaSources\Preferred', 'Transforms\Preferred') {
    "$list : $((Get-Item "Registry::HKEY_CURRENT_USER\Software\Classes\MediaFoundation\$list").ValueCount) names"
}
"handlers for all users: $((Get-ChildItem 'HKLM:\SOFTWARE\Microsoft\Windows Media Foundation\ByteStreamHandlers').Count)"
. C:\Check\sound.ps1
$player = if (Get-AppxPackage Microsoft.ZuneVideo) { 'Microsoft.ZuneVideo_8wekyb3d8bbwe!Microsoft.ZuneVideo' } else { 'Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic' }
function Measure-Case([string]$title) {
    Stop-Players
    $row = foreach ($file in 'tone.mp3', 'tone.wav') {
        $times = foreach ($round in 1..2) {
            $result = Measure-Start $player "C:\Check\sounds\$file"
            Stop-Players
            "$($result.Milliseconds)$(if ($result.Ours) { '*' })"
        }
        "$file $($times -join ' ')"
    }
    '{0,-44} {1}' -f $title, ($row -join '   ')
}
$player
Measure-Case 'everything'
reg.exe export "$classes\MediaSources" C:\Check\user\sources.reg /y | Out-Null
reg.exe export "$classes\Transforms" C:\Check\user\transforms.reg /y | Out-Null
reg.exe export 'HKCU\Software\Microsoft\Windows Media Foundation' C:\Check\user\handlers.reg /y | Out-Null
reg.exe delete "$classes\MediaSources" /f | Out-Null
Measure-Case 'no list of sources'
reg.exe import C:\Check\user\sources.reg 2>&1 | Out-Null
reg.exe delete "$classes\Transforms" /f | Out-Null
Measure-Case 'no list of decoders'
reg.exe delete "$classes\MediaSources" /f | Out-Null
Measure-Case 'neither'
reg.exe delete 'HKCU\Software\Microsoft\Windows Media Foundation' /f | Out-Null
Measure-Case 'nor the handlers of the user'
reg.exe import C:\Check\user\sources.reg 2>&1 | Out-Null
reg.exe import C:\Check\user\transforms.reg 2>&1 | Out-Null
reg.exe import C:\Check\user\handlers.reg 2>&1 | Out-Null
Measure-Case 'everything again'
""", 900)[1])
