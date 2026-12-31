
"""How long it takes until something is heard, with the players that Windows has."""
import json
code, output = machine.run("user", r"""
. C:\Check\sound.ps1
$apps = @('wmplayer')
if (Get-AppxPackage Microsoft.ZuneVideo) { $apps += 'Microsoft.ZuneVideo_8wekyb3d8bbwe!Microsoft.ZuneVideo' }
if (Get-AppxPackage Microsoft.ZuneMusic) { $apps += 'Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic' }
"Peak now: $([Sound]::Peak()); LibreCodec: $((Get-ItemProperty 'HKLM:\SOFTWARE\LibreCodecs' -ErrorAction Ignore).Version)"
Stop-Players
foreach ($player in $apps) {
    foreach ($file in 'tone.mp3', 'tone.m4a', 'tone.flac', 'tone.wav', 'film.mp4', 'film.mkv') {
        $row = foreach ($round in 1..3) {
            $result = Measure-Start $player "C:\Check\sounds\$file"
            Stop-Players
            if ($result -is [string]) { $result; break }
            "$($result.Milliseconds)$(if ($result.Ours) { '*' })"
        }
        '{0,-14} {1,-10} {2}' -f ($player -split '_')[0].Replace('Microsoft.', ''), $file, ($row -join '  ')
    }
}
""", 1500)
print(code, output)
