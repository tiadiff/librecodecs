
"""The corrected version: how long the lists are, how soon every format is heard, and which programs open pictures."""
code, output = machine.run("user", r"""
. C:\Check\look.ps1
. C:\Check\sound.ps1
$player = if ((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').CurrentBuild -lt 22000) { 'Microsoft.ZuneVideo_8wekyb3d8bbwe!Microsoft.ZuneVideo' } else { 'Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic' }
foreach ($list in 'MediaSources', 'Transforms') {
    $key = Get-Item "HKCU:\Software\Classes\MediaFoundation\$list\Preferred"
    "$list : $($key.ValueCount) names"
    $key.GetValueNames() | ForEach-Object { "$_=$($key.GetValue($_))" } | Group-Object { ($_ -split '=')[1] } | ForEach-Object {
        "   $($_.Name): $($_.Count)  $((@($_.Group | ForEach-Object { ($_ -split '=')[0] }) | Select-Object -First 14) -join ' ')"
    }
}
foreach ($extension in '.heic', '.dng', '.nef', '.3fr', '.psd', '.jxl', '.dds', '.qoi', '.iiq', '.kra', '.flv') {
    $machine = (Get-Item "HKLM:\SOFTWARE\Classes\$extension" -ErrorAction Ignore)
    $user = (Get-Item "HKCU:\Software\Classes\$extension" -ErrorAction Ignore)
    "$extension kind=[$([Look]::Association($extension, 20, $null))] app=[$([Look]::Association($extension, 4, $null))] all=[$(if ($machine) { $machine.GetValue('') })] user=[$(if ($user) { $user.GetValue('') })]"
}
Stop-Players
foreach ($file in 'tone.mp3', 'tone.wav', 'tone.m4a', 'tone.flac', 'film.mp4', 'film.mkv', 'flash.flv', 'theora.ogv', 'hevc.mkv', 'dvd.mpg', 'prores.mov', 'tone.wv', 'tone.tta', 'tone.dts', 'around.opus') {
    $times = foreach ($round in 1..2) {
        $result = Measure-Start $player "C:\Check\sounds\$file" 15000
        Stop-Players
        if ($result -is [string]) { $result } else { "$($result.Milliseconds)$(if ($result.Ours) { '*' })" }
    }
    '{0,-12} {1}' -f $file, ($times -join '  ')
}
""", 900)
print(code, output)
