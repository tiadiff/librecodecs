
"""How many names the lists may have, and whether one name for a component is enough to approve it for all types."""
import subprocess
folder = SHARE / "sounds"
tone = ["-f", "lavfi", "-i", "sine=frequency=440:duration=25:sample_rate=48000"]
picture = ["-f", "lavfi", "-i", "testsrc2=size=640x360:rate=30:duration=25"]
def make(*arguments):
    done = subprocess.run(["ffmpeg", "-v", "error", "-y", *map(str, arguments)], capture_output=True, text=True)
    if done.returncode:
        print(str(arguments[-1]), done.stderr[-200:])
make(*picture, *tone, "-c:v", "flv1", "-ar", "44100", "-c:a", "libmp3lame", "-shortest", folder / "flash.flv")
make(*picture, *tone, "-c:v", "libtheora", "-c:a", "libvorbis", "-ac", "2", "-shortest", folder / "theora.ogv")
make(*picture, *tone, "-c:v", "libx265", "-x265-params", "log-level=error", "-pix_fmt", "yuv420p", "-c:a", "dca", "-strict", "-2", "-shortest", folder / "hevc.mkv")
make(*picture, *tone, "-c:v", "mpeg2video", "-c:a", "mp2", "-shortest", folder / "dvd.mpg")
make(*picture, *tone, "-c:v", "prores_ks", "-c:a", "pcm_s16le", "-shortest", folder / "prores.mov")
make(*tone, "-c:a", "wavpack", folder / "tone.wv")
make(*tone, "-c:a", "tta", folder / "tone.tta")
make(*tone, "-c:a", "dca", "-strict", "-2", folder / "tone.dts")
make(*tone, "-ac", "6", "-c:a", "libopus", "-mapping_family", "1", folder / "around.opus")
names = sorted(file.name for file in folder.iterdir())
print(names)
code, output = machine.run("user", r"""
foreach ($file in 'NAMES' -split ',') { if (-not (Test-Path "C:\Check\sounds\$file")) { Get-Shared "sounds/$file" "C:\Check\sounds\$file" } }
. C:\Check\sound.ps1
$player = if ((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').CurrentBuild -lt 22000) { 'Microsoft.ZuneVideo_8wekyb3d8bbwe!Microsoft.ZuneVideo' } else { 'Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic' }
$root = 'HKCU:\Software\Classes\MediaFoundation'
$sources = "$root\MediaSources\Preferred"
$decoders = "$root\Transforms\Preferred"
function Read-List([string]$path) {
    $key = Get-Item $path
    $list = [ordered]@{}
    foreach ($name in $key.GetValueNames()) { $list[$name] = $key.GetValue($name) }
    $list
}
function Write-List([string]$path, $list) {
    if (Test-Path $path) { Remove-Item $path -Recurse }
    New-Item $path -Force | Out-Null
    foreach ($name in $list.Keys) { New-ItemProperty $path -Name $name -Value $list[$name] | Out-Null }
}
function Select-First($list, [int]$count) {
    $part = [ordered]@{}
    foreach ($name in @($list.Keys | Select-Object -First $count)) { $part[$name] = $list[$name] }
    $part
}
function Measure-Case([string]$title, [string[]]$files = @('tone.mp3', 'tone.wav'), [int]$rounds = 2) {
    Stop-Players
    $row = foreach ($file in $files) {
        $times = foreach ($round in 1..$rounds) {
            $result = Measure-Start $player "C:\Check\sounds\$file" 15000
            Stop-Players
            if ($result -is [string]) { $result } else { "$($result.Milliseconds)$(if ($result.Ours) { '*' })" }
        }
        "$file $($times -join ' ')"
    }
    '{0,-34} {1}' -f $title, ($row -join ' | ')
}
$allSources = Read-List $sources
$allDecoders = Read-List $decoders
"sources $($allSources.Count), decoders $($allDecoders.Count)"
$allSources.Values | Group-Object | ForEach-Object { "  source $($_.Name): $($_.Count)" }
$allDecoders.Values | Group-Object | ForEach-Object { "  decoder $($_.Name): $($_.Count)" }
$many = 'flash.flv', 'theora.ogv', 'hevc.mkv', 'dvd.mpg', 'prores.mov', 'tone.wv', 'tone.tta', 'tone.dts', 'around.opus', 'film.mp4'
Measure-Case 'all names'
Measure-Case 'all names' $many 1
try {
    foreach ($part in 350, 175, 90, 45) {
        Write-List $decoders (Select-First $allDecoders $part)
        Write-List $sources ([ordered]@{})
        Measure-Case "decoders $part, no sources"
    }
    # One name for each component, and nothing else.
    $handler = @($allSources.Values | Group-Object | Sort-Object Count -Descending)[0].Name
    $rest = [ordered]@{}
    foreach ($name in $allSources.Keys) { if ($allSources[$name] -ne $handler) { $rest[$name] = $allSources[$name] } }
    $rest['LibreCodecs'] = $handler
    Write-List $sources $rest
    $few = [ordered]@{}
    foreach ($group in $allDecoders.Values | Group-Object) {
        $few[@($allDecoders.Keys | Where-Object { $allDecoders[$_] -eq $group.Name })[0]] = $group.Name
    }
    Write-List $decoders $few
    "few: sources $($rest.Count), decoders $($few.Count)"
    Measure-Case 'one name for each'
    Measure-Case 'one name for each' $many 1
} finally {
    Write-List $sources $allSources
    Write-List $decoders $allDecoders
}
Measure-Case 'all names again'
""".replace("NAMES", ",".join(names)), 1500)
print(code, output)
