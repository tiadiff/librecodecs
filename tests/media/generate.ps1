<#
.SYNOPSIS
    Generates the media files used by the test suite.

.DESCRIPTION
    Every file is synthetic (FFmpeg test patterns and tones), so the repository contains no third-party
    footage. The files are committed: running this script is only needed to add or change a sample.
    It needs an ffmpeg.exe with libx265, libaom, libvpx, libtheora, libopus and libvorbis.
    Pictures, subtitles, Dolby Vision, VC-1, a special film in VP9 and music that consists of notes come from
    generate_pictures.py, generate_subtitles.py, generate_dolby_vision.py, generate_vc1.py, generate_vp9.py and
    generate_music.py.
#>
[CmdletBinding()]
param(
    [string]$FFmpeg = 'ffmpeg',
    [string]$OutputDirectory,
    # Regenerate only the samples whose name matches this wildcard.
    [string]$Name = '*'
)

$ErrorActionPreference = 'Stop'
if (-not $OutputDirectory) { $OutputDirectory = $PSScriptRoot }

$pattern = 'testsrc2=size=320x180:rate=30:duration=1'
$tone = 'sine=frequency=440:sample_rate=48000:duration=1'
$surround = 'aevalsrc=0.2*sin(2*PI*220*t)|0.2*sin(2*PI*330*t)|0.2*sin(2*PI*440*t)|0.2*sin(2*PI*60*t)|0.2*sin(2*PI*550*t)|0.2*sin(2*PI*660*t):c=5.1:s=48000:d=1'

# FFmpeg gives most surround sound this arrangement, for which AAC has no number.
$side = 'pan=5.1(side)|c0=c0|c1=c1|c2=c2|c3=c3|c4=c4|c5=c5'
$eight = 'pan=7.1|c0=c0|c1=c1|c2=c2|c3=c3|c4=c4|c5=c5|c6=c0|c7=c1'

$palette = 'split[a][b];[a]palettegen[p];[b][p]paletteuse'
$palettes = 'split[a][b];[a]palettegen=stats_mode=single[p];[b][p]paletteuse=new=1' # a new one for every picture

$x265 = @('-c:v', 'libx265', '-preset', 'medium', '-x265-params', 'log-level=error:keyint=15:bframes=3:pools=1:frame-threads=1')
$aom = @('-c:v', 'libaom-av1', '-cpu-used', '6', '-crf', '30', '-g', '15', '-threads', '1')
$vpx9 = @('-c:v', 'libvpx-vp9', '-crf', '32', '-b:v', '0', '-g', '15', '-threads', '1')

# name = arguments after the inputs. Video samples get the pattern as input 0, audio samples the tone.
$video = [ordered]@{
    'hevc-main.mp4'         = $x265 + @('-pix_fmt', 'yuv420p', '-tag:v', 'hvc1')
    'hevc-main.mkv'         = $x265 + @('-pix_fmt', 'yuv420p')
    'hevc-main.ts'          = $x265 + @('-pix_fmt', 'yuv420p')
    'hevc-main.hevc'        = $x265 + @('-pix_fmt', 'yuv420p')
    'hevc-small.hevc'       = @('-vf', 'scale=192:108') + $x265 + @('-pix_fmt', 'yuv420p', '-frames:v', '10')
    'hevc-main10-hdr.mp4'   = @('-c:v', 'libx265', '-preset', 'medium', '-pix_fmt', 'yuv420p10le', '-tag:v', 'hvc1', '-x265-params',
        'log-level=error:keyint=15:pools=1:frame-threads=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,50):max-cll=1000,400')
    'hevc-422-10.mp4'       = $x265 + @('-pix_fmt', 'yuv422p10le', '-tag:v', 'hvc1')
    # The other pictures of the range extensions that graphics cards know.
    'hevc-420-12.mp4'       = $x265 + @('-pix_fmt', 'yuv420p12le', '-tag:v', 'hvc1', '-frames:v', '8')
    'hevc-422.mp4'          = $x265 + @('-pix_fmt', 'yuv422p', '-tag:v', 'hvc1', '-frames:v', '8')
    'hevc-422-12.mp4'       = $x265 + @('-pix_fmt', 'yuv422p12le', '-tag:v', 'hvc1', '-frames:v', '8')
    'hevc-444.mp4'          = $x265 + @('-pix_fmt', 'yuv444p', '-tag:v', 'hvc1', '-frames:v', '8')
    'hevc-444-10.mp4'       = $x265 + @('-pix_fmt', 'yuv444p10le', '-tag:v', 'hvc1', '-frames:v', '8')
    'hevc-444-12.mp4'       = $x265 + @('-pix_fmt', 'yuv444p12le', '-tag:v', 'hvc1', '-frames:v', '8')
    # With nine pictures in use at the same time, which graphics cards of NVIDIA mix up if they do not get enough memory.
    'hevc-444-many.mp4'     = @('-c:v', 'libx265', '-preset', 'medium', '-pix_fmt', 'yuv444p', '-tag:v', 'hvc1', '-frames:v', '20', '-x265-params',
        'log-level=error:keyint=50:bframes=0:ref=8:pools=1:frame-threads=1')
    # Pictures that refer to nine others, which is one more than allowed. No graphics card can decode them, and this only
    # turns out in the middle of the film, after the second key frame.
    'hevc-nine-references.mp4' = @('-c:v', 'libx265', '-preset', 'medium', '-pix_fmt', 'yuv420p', '-tag:v', 'hvc1',
        '-force_key_frames', 'expr:eq(n,4)', '-forced-idr', '1', '-x265-params',
        'log-level=error:keyint=50:open-gop=0:scenecut=0:bframes=1:b-adapt=0:ref=9:pools=1:frame-threads=1')
    # Larger than Full HD, so that another graphics card helps if that of the player cannot decode it.
    'hevc-420-12-large.mp4' = @('-vf', 'scale=2560:1440:flags=neighbor') + $x265 + @('-pix_fmt', 'yuv420p12le', '-tag:v', 'hvc1', '-frames:v', '12')
    'hevc-422-10-large.mp4' = @('-vf', 'scale=2560:1440:flags=neighbor') + $x265 + @('-pix_fmt', 'yuv422p10le', '-tag:v', 'hvc1', '-frames:v', '12')
    # In layers for 7.5, 15 and 30 pictures per second.
    'hevc-layers.mp4'       = @('-c:v', 'libx265', '-preset', 'medium', '-pix_fmt', 'yuv420p', '-tag:v', 'hvc1', '-x265-params',
        'log-level=error:keyint=15:bframes=3:b-adapt=0:temporal-layers=3:pools=1:frame-threads=1')
    # Without colour, and with a matrix that hardly anybody uses.
    'hevc-grey.mp4'         = @('-c:v', 'libx265', '-preset', 'medium', '-pix_fmt', 'gray10le', '-tag:v', 'hvc1', '-frames:v', '10', '-x265-params',
        'log-level=error:keyint=15:bframes=3:pools=1:frame-threads=1:range=limited')
    'hevc-ycgco.mp4'        = @('-c:v', 'libx265', '-preset', 'medium', '-pix_fmt', 'yuv444p', '-tag:v', 'hvc1', '-frames:v', '4', '-x265-params',
        'log-level=error:keyint=15:bframes=3:pools=1:frame-threads=1:colormatrix=ycgco')
    'av1-small.mp4'         = @('-vf', 'scale=256:144') + $aom + @('-pix_fmt', 'yuv420p', '-frames:v', '6')
    'av1-main.mp4'          = $aom + @('-pix_fmt', 'yuv420p')
    'av1-main.mkv'          = $aom + @('-pix_fmt', 'yuv420p')
    'av1-main10.mp4'        = $aom + @('-pix_fmt', 'yuv420p10le')
    'av1-main.ivf'          = $aom + @('-pix_fmt', 'yuv420p')
    'vp9-profile0.webm'     = $vpx9 + @('-pix_fmt', 'yuv420p')
    'vp9-profile2.webm'     = $vpx9 + @('-pix_fmt', 'yuv420p10le', '-profile:v', '2')
    'vp8.webm'              = @('-c:v', 'libvpx', '-crf', '20', '-b:v', '500k', '-threads', '1', '-pix_fmt', 'yuv420p')
    'mpeg2.ts'              = @('-c:v', 'mpeg2video', '-q:v', '4', '-bf', '2', '-g', '12', '-pix_fmt', 'yuv420p')
    'mpeg2.mpg'             = @('-c:v', 'mpeg2video', '-q:v', '4', '-bf', '2', '-g', '12', '-pix_fmt', 'yuv420p')
    'mpeg2-interlaced.ts'   = @('-vf', 'tinterlace=interleave_top,setfield=tff', '-c:v', 'mpeg2video', '-q:v', '4', '-flags:v', '+bitexact+ildct+ilme', '-pix_fmt', 'yuv420p')
    'mpeg1.mpg'             = @('-c:v', 'mpeg1video', '-q:v', '4', '-pix_fmt', 'yuv420p')
    # As cameras for television record it.
    'mpeg2-422.mxf'         = @('-vf', 'tinterlace=interleave_top,setfield=tff,setpts=N/30/TB,fps=30', '-c:v', 'mpeg2video', '-profile:v', '0', '-level:v', '2', '-q:v', '4', '-flags:v', '+bitexact+ildct+ilme', '-pix_fmt', 'yuv422p')
    'mpeg2-422.mkv'         = @('-c:v', 'mpeg2video', '-profile:v', '0', '-level:v', '2', '-q:v', '4', '-pix_fmt', 'yuv422p', '-frames:v', '6')
    'h264-422-10.mxf'       = @('-c:v', 'libx264', '-preset', 'veryfast', '-threads', '1', '-g', '1', '-pix_fmt', 'yuv422p10le', '-frames:v', '6')
    'h264-422-10.mp4'       = @('-c:v', 'libx264', '-preset', 'veryfast', '-threads', '1', '-g', '1', '-pix_fmt', 'yuv422p10le', '-frames:v', '6')
    'h264-422-10.ts'        = @('-c:v', 'libx264', '-preset', 'veryfast', '-threads', '1', '-g', '1', '-pix_fmt', 'yuv422p10le', '-frames:v', '4')
    'h264-422-10.avi'       = @('-c:v', 'libx264', '-preset', 'veryfast', '-threads', '1', '-g', '1', '-pix_fmt', 'yuv422p10le', '-frames:v', '6')
    'h264.mpg'              = @('-c:v', 'libx264', '-preset', 'veryfast', '-threads', '1', '-pix_fmt', 'yuv420p', '-frames:v', '15')
    'mpeg2-422.mpg'         = @('-c:v', 'mpeg2video', '-profile:v', '0', '-level:v', '2', '-q:v', '4', '-pix_fmt', 'yuv422p', '-frames:v', '4')
    'prores-422hq.mov'      = @('-c:v', 'prores_ks', '-profile:v', '3', '-pix_fmt', 'yuv422p10le', '-frames:v', '6')
    # The height is not a multiple of 4, like that of television in America.
    'prores-interlaced.mov' = @('-vf', 'tinterlace=interleave_top,setfield=tff,crop=320:178', '-c:v', 'prores_ks', '-profile:v', '2', '-flags:v', '+bitexact+ildct', '-pix_fmt', 'yuv422p10le', '-frames:v', '6')
    'prores-4444.mov'       = @('-c:v', 'prores_ks', '-profile:v', '4', '-pix_fmt', 'yuva444p10le', '-frames:v', '4')
    'dnxhr-hq.mov'          = @('-c:v', 'dnxhd', '-profile:v', 'dnxhr_hq', '-pix_fmt', 'yuv422p', '-frames:v', '6')
    'dnxhr-hq.mxf'          = @('-c:v', 'dnxhd', '-profile:v', 'dnxhr_hq', '-pix_fmt', 'yuv422p', '-frames:v', '6')
    # In two tiles. The second one is too narrow for the transform that goes row by row, and is decoded in FFmpeg's way.
    'jpeg2000.mov'          = @('-c:v', 'jpeg2000', '-pred', '1', '-format', 'j2k', '-pix_fmt', 'yuv422p', '-frames:v', '4')
    # With the other transform, which has losses.
    'jpeg2000-10.mov'       = @('-c:v', 'jpeg2000', '-pred', '0', '-format', 'j2k', '-q:v', '4', '-tile_width', '320', '-tile_height', '180',
        '-pix_fmt', 'yuv422p10le', '-frames:v', '4')
    'ffv1.mkv'              = @('-c:v', 'ffv1', '-level', '3', '-pix_fmt', 'yuv420p', '-frames:v', '6')
    'huffyuv.avi'           = @('-c:v', 'huffyuv', '-pix_fmt', 'yuv422p', '-frames:v', '4')
    'utvideo-rgb.avi'       = @('-c:v', 'utvideo', '-pix_fmt', 'gbrp', '-frames:v', '4')
    # Key frames only: libtheora 1.2 writes damaged frames between them.
    'theora.ogv'            = @('-c:v', 'libtheora', '-g', '1', '-q:v', '7', '-pix_fmt', 'yuv420p', '-frames:v', '10')
    'xvid.avi'              = @('-c:v', 'mpeg4', '-vtag', 'XVID', '-q:v', '4', '-bf', '2', '-pix_fmt', 'yuv420p')
    'h263-plus.avi'         = @('-c:v', 'h263p', '-q:v', '4', '-pix_fmt', 'yuv420p', '-frames:v', '10')
    'sorenson.flv'          = @('-c:v', 'flv', '-q:v', '4', '-pix_fmt', 'yuv420p')
    'h264.flv'              = @('-c:v', 'libx264', '-preset', 'veryfast', '-threads', '1', '-pix_fmt', 'yuv420p')
    'h264.avi'              = @('-c:v', 'libx264', '-preset', 'veryfast', '-threads', '1', '-pix_fmt', 'yuv420p', '-frames:v', '15')
    'h264-no-b.avi'         = @('-c:v', 'libx264', '-preset', 'veryfast', '-threads', '1', '-bf', '0', '-pix_fmt', 'yuv420p', '-frames:v', '4')
    'cinepak.avi'           = @('-c:v', 'cinepak', '-pix_fmt', 'rgb24', '-frames:v', '6')
    'qtrle.mov'             = @('-c:v', 'qtrle', '-pix_fmt', 'rgb24', '-frames:v', '4')
    'png.mov'               = @('-c:v', 'png', '-pix_fmt', 'rgb24', '-frames:v', '4')
    # QuickTime makes films of any pictures.
    'gif.mov'               = @('-vf', $palette, '-c:v', 'gif', '-frames:v', '2')
    'targa.mov'             = @('-c:v', 'targa', '-pix_fmt', 'bgr24', '-frames:v', '2')
    # Windows can show these pictures, but does not know this name for them.
    'yuyv.avi'              = @('-vf', 'scale=160:90', '-c:v', 'rawvideo', '-vtag', 'YUYV', '-pix_fmt', 'yuyv422', '-frames:v', '2')
    # 256 colours, described by the file
    'smc.mov'               = @('-vf', $palette, '-c:v', 'smc', '-frames:v', '4')
    'msrle.avi'             = @('-vf', $palette, '-c:v', 'msrle', '-frames:v', '4')
    'msrle-palettes.avi'    = @('-vf', $palettes, '-c:v', 'msrle', '-frames:v', '4')
    'dv.mov'                = @('-vf', 'scale=720:480', '-r', '30000/1001', '-c:v', 'dvvideo', '-pix_fmt', 'yuv411p', '-frames:v', '2')
    'rv20.rm'               = @('-vf', 'scale=352:288', '-c:v', 'rv20', '-q:v', '4', '-pix_fmt', 'yuv420p')
    # Formats that hardly anybody has, for which Windows does not even have a name.
    'asv2.avi'              = @('-vf', 'scale=320:176', '-c:v', 'asv2', '-q:v', '4', '-pix_fmt', 'yuv420p', '-frames:v', '4')
    'dirac.mkv'             = @('-c:v', 'vc2', '-b:v', '8M', '-pix_fmt', 'yuv422p', '-strict', '-1', '-frames:v', '3')
    'snow.avi'              = @('-c:v', 'snow', '-q:v', '4', '-pix_fmt', 'yuv420p', '-frames:v', '10')
    'zlib.avi'              = @('-c:v', 'zlib', '-pix_fmt', 'bgr24', '-frames:v', '4')
    'jpegls.avi'            = @('-c:v', 'jpegls', '-pix_fmt', 'rgb24', '-frames:v', '2')
    'flashsv.flv'           = @('-c:v', 'flashsv', '-pix_fmt', 'bgr24', '-frames:v', '4')
    'speedhq.mov'           = @('-c:v', 'speedhq', '-pix_fmt', 'yuv422p', '-frames:v', '2')
    'roq.roq'               = @('-vf', 'scale=256:128', '-c:v', 'roqvideo', '-q:v', '10', '-strict', '-1', '-frames:v', '10')
}

$audio = [ordered]@{
    'ac3-51.ac3'       = @('surround', '-c:a', 'ac3', '-b:a', '384k')
    'ac3-51.mkv'       = @('surround', '-c:a', 'ac3', '-b:a', '384k')
    'eac3-51.mp4'      = @('surround', '-c:a', 'eac3', '-b:a', '384k')
    'eac3-51.mkv'      = @('surround', '-c:a', 'eac3', '-b:a', '384k')
    'dts-51.mkv'       = @('surround', '-c:a', 'dca', '-strict', '-2', '-b:a', '768k')
    'dts-51.dts'       = @('surround', '-c:a', 'dca', '-strict', '-2', '-b:a', '768k')
    'truehd-51.mkv'    = @('surround', '-c:a', 'truehd', '-strict', '-2')
    'opus-51.mkv'      = @('surround', '-c:a', 'libopus', '-b:a', '256k', '-mapping_family', '1')
    'opus-51.opus'     = @('surround', '-c:a', 'libopus', '-b:a', '256k', '-mapping_family', '1', '-fflags', '+bitexact')
    'vorbis-51.mkv'    = @('surround', '-c:a', 'libvorbis', '-q:a', '5')
    'vorbis.ogg'       = @('tone', '-c:a', 'libvorbis', '-q:a', '4')
    'vorbis.mkv'       = @('tone', '-c:a', 'libvorbis', '-q:a', '4')
    'opus.mkv'         = @('tone', '-c:a', 'libopus', '-b:a', '64k')
    'opus.ogg'         = @('tone', '-c:a', 'libopus', '-b:a', '64k')
    'wavpack.wv'       = @('tone', '-c:a', 'wavpack')
    'tta.tta'          = @('tone', '-c:a', 'tta')
    'dvd-pcm.mpg'      = @('tone', '-c:a', 'pcm_dvd', '-f', 'vob')
    'pcm.mkv'          = @('tone', '-c:a', 'pcm_s16le', '-ac', '2', '-t', '0.3')
    'adpcm.wav'        = @('tone', '-c:a', 'adpcm_ima_wav')
    'mp2.mp4'          = @('tone', '-c:a', 'mp2', '-b:a', '64k')
    'mp3.mp4'          = @('tone', '-c:a', 'libmp3lame', '-b:a', '48k', '-t', '0.5')
    'alac.m4a'         = @('tone', '-c:a', 'alac')
    'aac-51.flv'       = @('surround', '-c:a', 'aac', '-b:a', '384k')
    'aac-51-side.mp4'  = @('surround', '-af', $side, '-c:a', 'aac', '-b:a', '384k')
    'aac-51-side.ts'   = @('surround', '-af', $side, '-c:a', 'aac', '-b:a', '384k')
    'aac-71.mkv'       = @('surround', '-af', $eight, '-c:a', 'aac', '-b:a', '256k', '-t', '0.2')
    'aac-71.aac'       = @('surround', '-af', $eight, '-c:a', 'aac', '-b:a', '256k', '-t', '0.2')
    'alac-51.mkv'      = @('surround', '-c:a', 'alac', '-sample_fmt', 's16p', '-t', '0.1')
    'flac.flac'        = @('tone', '-c:a', 'flac', '-sample_fmt', 's16')
    'flac.avi'         = @('tone', '-c:a', 'flac', '-sample_fmt', 's16', '-t', '0.3')
    'flac-32.flac'     = @('tone', '-c:a', 'flac', '-sample_fmt', 's32', '-bits_per_raw_sample', '32', '-strict', '-2')
    'bluray-pcm.m2ts'  = @('tone', '-c:a', 'pcm_bluray', '-t', '0.1', '-f', 'mpegts', '-mpegts_m2ts_mode', '1')
    'truehd.m2ts'      = @('tone', '-c:a', 'truehd', '-strict', '-2', '-t', '0.2', '-f', 'mpegts', '-mpegts_m2ts_mode', '1')
    # Blu-ray Discs have no AAC, so it is announced as something private.
    'aac.m2ts'         = @('tone', '-c:a', 'aac', '-b:a', '64k', '-t', '0.2', '-f', 'mpegts', '-mpegts_m2ts_mode', '1')
    'aac.ts'           = @('tone', '-c:a', 'aac', '-b:a', '64k', '-t', '0.2')
    'opus.ts'          = @('tone', '-c:a', 'libopus', '-b:a', '64k', '-t', '0.2')
    'alac.mp4'         = @('tone', '-c:a', 'alac', '-t', '0.2')
    'ac3.mov'          = @('tone', '-c:a', 'ac3', '-b:a', '96k', '-t', '0.2')
    'pcm.mov'          = @('tone', '-c:a', 'pcm_s16be', '-ar', '8000')
    'languages.mkv'    = @('tone', '-map', '0:a', '-map', '0:a', '-c:a', 'libopus', '-b:a', '64k', '-t', '0.2', '-disposition:a:0', '0', '-disposition:a:1', 'default')
    'late.mkv'         = @('tone', '-c:a', 'libopus', '-b:a', '64k', '-t', '0.2', '-output_ts_offset', '100')
    'adx.adx'          = @('tone', '-c:a', 'adpcm_adx')
    'sbc.sbc'          = @('tone', '-c:a', 'sbc', '-b:a', '192k')
    'mlp.mlp'          = @('tone', '-c:a', 'mlp', '-strict', '-2')
    's302m.ts'         = @('tone', '-c:a', 's302m', '-ac', '2', '-strict', '-2', '-t', '0.2')
}

# Audio and video together: the case a player actually meets.
$wmv = @('-vf', 'scale=160:90', '-c:v', 'wmv2', '-q:v', '8', '-g', '10', '-pix_fmt', 'yuv420p', '-c:a', 'wmav2', '-b:a', '32k', '-ar', '44100', '-ac', '1')
$movies = [ordered]@{
    'movie-hevc-eac3.mkv' = $x265 + @('-pix_fmt', 'yuv420p', '-c:a', 'eac3', '-b:a', '384k')
    'movie-av1-opus.webm' = $aom + @('-pix_fmt', 'yuv420p', '-c:a', 'libopus', '-b:a', '128k')
    'movie-mpeg2-ac3.ts'  = @('-c:v', 'mpeg2video', '-q:v', '4', '-bf', '2', '-g', '12', '-pix_fmt', 'yuv420p', '-c:a', 'ac3', '-b:a', '384k')
    'movie-mpeg1-mp2.mpg' = @('-vf', 'scale=128:96', '-c:v', 'mpeg1video', '-q:v', '6', '-pix_fmt', 'yuv420p', '-c:a', 'mp2', '-ac', '2', '-b:a', '64k', '-t', '0.2')
    'movie-flv.flv'       = @('-c:v', 'flv', '-q:v', '4', '-pix_fmt', 'yuv420p', '-c:a', 'libmp3lame', '-ar', '44100', '-ac', '2')
    'movie.avi'           = @('-vf', 'scale=160:90', '-c:v', 'mpeg4', '-vtag', 'XVID', '-q:v', '6', '-g', '10', '-pix_fmt', 'yuv420p', '-c:a', 'libmp3lame', '-b:a', '64k', '-ac', '1')
    'movie.rm'            = @('-vf', 'scale=160:96', '-c:v', 'rv10', '-q:v', '6', '-g', '10', '-pix_fmt', 'yuv420p', '-c:a', 'ac3', '-b:a', '64k', '-ac', '1')
    'movie.swf'           = @('-vf', 'scale=160:90', '-c:v', 'flv', '-q:v', '6', '-pix_fmt', 'yuv420p', '-c:a', 'libmp3lame', '-b:a', '64k', '-ar', '44100', '-ac', '1')
    # As Windows recorded television once
    'movie.wtv'           = @('-vf', 'scale=128:96', '-c:v', 'mpeg2video', '-q:v', '8', '-pix_fmt', 'yuv420p', '-c:a', 'mp2', '-b:a', '64k', '-ac', '2')
    'movie.wmv'           = $wmv
    # A picture always comes together with its sound, which takes 1/30 s.
    'movie-amv.amv'       = @('-vf', 'scale=160:120', '-c:v', 'amv', '-strict', '-1', '-q:v', '4', '-pix_fmt', 'yuvj420p',
        '-c:a', 'adpcm_ima_amv', '-ar', '22050', '-ac', '1', '-block_size', '735')
}

# What is there when nobody has finished a recording. The first is as browsers write it, without a length or an index.
$recordings = [ordered]@{
    'recording.webm' = @('-c:v', 'libvpx', '-g', '15', '-b:v', '300k', '-threads', '1', '-pix_fmt', 'yuv420p',
        '-c:a', 'libopus', '-b:a', '32k', '-live', '1', '-cluster_time_limit', '300')
    'recording.mp4'  = $x265 + @('-pix_fmt', 'yuv420p', '-tag:v', 'hvc1', '-c:a', 'aac', '-b:a', '48k',
        '-movflags', 'frag_keyframe+empty_moov')
    # From the middle of a broadcast, whose times go on
    'late.wmv'       = $wmv + @('-output_ts_offset', '100')
}

# With a lock, for which Windows would have to ask for the key.
$locked = @(
    '-f', 'lavfi', '-i', $pattern, '-c:v', 'libx264', '-preset', 'veryfast', '-g', '5', '-threads', '1', '-pix_fmt', 'yuv420p', '-frames:v', '10'
    '-movflags', 'frag_keyframe+empty_moov', '-encryption_scheme', 'cenc-aes-ctr'
    '-encryption_key', '76a6c65c5ea762046bd749a2e632ccbb', '-encryption_kid', 'a7e61c373e219033c21091fa607bf3b8'
)

# Long enough that the end stays far away while a player jumps from one place to another.
$longMovie = @(
    '-f', 'lavfi', '-i', 'testsrc2=size=160x90:rate=10:duration=10'
    '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=44100:duration=10'
    '-c:v', 'flv', '-g', '10', '-q:v', '20', '-pix_fmt', 'yuv420p', '-c:a', 'libmp3lame', '-b:a', '32k', '-ac', '1'
)

# What a receiver gets on one channel.
$twoPrograms = @(
    '-f', 'lavfi', '-i', 'testsrc2=size=160x96:rate=25:duration=1', '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=48000:duration=1'
    '-f', 'lavfi', '-i', 'testsrc=size=128x96:rate=25:duration=1', '-f', 'lavfi', '-i', 'sine=frequency=880:sample_rate=48000:duration=1'
    '-map', '0:v', '-map', '1:a', '-map', '2:v', '-map', '3:a'
    '-c:v', 'mpeg2video', '-q:v', '10', '-g', '12', '-bf', '2', '-pix_fmt', 'yuv420p', '-c:a', 'mp2', '-b:a', '64k', '-ac', '1'
    '-program', 'program_num=1:st=0:st=1', '-program', 'program_num=2:st=2:st=3'
)

# A bare stream that does not say how fast it is, and has more pictures than FFmpeg looks at in the beginning.
$untimed = @(
    '-f', 'lavfi', '-i', 'testsrc2=size=64x64:rate=25:duration=5', '-c:v', 'libx265', '-preset', 'medium', '-crf', '40', '-pix_fmt', 'yuv420p'
    '-x265-params', 'log-level=error:keyint=50:pools=1:frame-threads=1:vui-timing-info=0:info=0'
)

# Music with everything that programs for it write into a file.
$tags = @(
    "title=Caf$([char]0xe9) at Night", 'artist=First Artist;Second Artist', 'album=The Album', 'album_artist=The Band'
    'genre=Jazz', 'date=2019-05-17', 'track=3/12', 'disc=1/2', 'composer=The Composer', 'comment=A comment'
    'copyright=Nobody', 'publisher=The Label', 'encoded_by=A program'
) | ForEach-Object { '-metadata', $_ }
$tagged = [ordered]@{
    'tagged.aiff' = @('-i', (Join-Path $PSScriptRoot 'picture.png'), '-map', '0', '-map', '1', '-ac', '1', '-ar', '8000', '-t', '0.2',
        '-c:a', 'pcm_s16be', '-write_id3v2', '1', '-vf', 'scale=96:72', '-c:v', 'mjpeg', '-q:v', '5', '-pix_fmt', 'yuvj420p',
        '-disposition:v', 'attached_pic')
    'tagged.opus' = @('-c:a', 'libopus', '-b:a', '16k', '-t', '0.2')
}

# Pictures that are not meant for an ordinary screen, made from picture.png (see generate_pictures.py).
$toLinear = 'format=gbrpf32le,zscale=tin=iec61966-2-1:pin=bt709:min=gbr:rin=full:r=full'
$pictures = [ordered]@{
    'picture-hdr.avif'  = @('-vf', "${toLinear}:t=smpte2084:p=bt2020:m=bt2020nc:npl=203,format=yuv420p10le")
    'picture-wide.avif' = @('-vf', "${toLinear}:t=iec61966-2-1:p=smpte432:m=bt470bg,format=yuv420p10le")
}

$common = @('-hide_banner', '-loglevel', 'error', '-y', '-fflags', '+bitexact')
$bitexact = @('-flags:a', '+bitexact', '-map_metadata', '-1')

function Invoke-FFmpeg([string]$file, [string[]]$arguments) {
    if ($file -notlike $Name) { return }
    $target = Join-Path $OutputDirectory $file
    # Only the last flags count, so a sample that needs others has to bring all of them.
    if ($arguments -notcontains '-flags:v') { $arguments += @('-flags:v', '+bitexact') }
    & $FFmpeg @common @arguments @bitexact $target
    if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed for $file" }
    Write-Checksums $file $target
    '{0,-24} {1,8:N0} bytes' -f $file, (Get-Item $target).Length
}

# These pictures can be delivered without any loss, so the tests compare them bit by bit with what this
# ffmpeg.exe decodes. It is a different build than the one inside LibreCodecs.
function Write-Checksums([string]$file, [string]$target) {
    if ($file -match '^(picture|tagged|locked)' -or
        $file -in 'movie-long.flv', 'movie.avi', 'movie.wmv', 'late.wmv', 'two-programs.ts') { return }
    $probe = Join-Path (Split-Path (Get-Command $FFmpeg).Source) 'ffprobe.exe'
    $format = & $probe -v error -select_streams v:0 -show_entries stream=pix_fmt -of csv=p=0 $target | Select-Object -First 1
    $delivered = @{
        'yuv420p'     = 'nv12'
        'yuvj420p'    = 'nv12'
        'yuv420p10le' = 'p010le'
        'yuv422p'     = 'yuyv422'
        'yuyv422'     = 'yuyv422'
        'yuv422p10le' = 'y210le'
        'rgb24'       = 'bgr0'
        'bgr24'       = 'bgr0'
        'pal8'        = 'bgr0'
        'bgra'        = 'bgr0'
        'gbrp'        = 'bgr0'
    }["$format".Trim(',')]
    if ($delivered) {
        & $FFmpeg @common -i $target -map 0:v:0 -fps_mode passthrough -pix_fmt $delivered -f framemd5 "$target.framemd5"
        if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed to decode $file" }
    }
}

foreach ($file in $video.Keys) {
    Invoke-FFmpeg $file (@('-f', 'lavfi', '-i', $pattern) + $video[$file] + @('-an'))
}
foreach ($file in $audio.Keys) {
    $source, $rest = $audio[$file]
    $generator = if ($source -eq 'surround') { $surround } else { $tone }
    Invoke-FFmpeg $file (@('-f', 'lavfi', '-i', $generator) + $rest)
}
foreach ($file in $tagged.Keys) {
    Invoke-FFmpeg $file (@('-f', 'lavfi', '-i', $tone) + $tagged[$file] + $tags)
}
# A video of a phone that was turned.
Invoke-FFmpeg 'hevc-rotated.mp4' @('-display_rotation', '90', '-i', (Join-Path $OutputDirectory 'hevc-main.mp4'), '-c', 'copy')
# A stream that wants less to be seen than there is in its pictures.
Invoke-FFmpeg 'hevc-cropped.hevc' @('-i', (Join-Path $OutputDirectory 'hevc-small.hevc'), '-c', 'copy',
    '-bsf:v', 'hevc_metadata=crop_left=6:crop_right=10:crop_top=2:crop_bottom=6')
foreach ($file in $pictures.Keys) {
    $source = @('-i', (Join-Path $PSScriptRoot 'picture.png'))
    Invoke-FFmpeg $file ($source + $pictures[$file] + @('-c:v', 'libaom-av1', '-still-picture', '1', '-crf', '18'))
}
foreach ($file in $movies.Keys) {
    Invoke-FFmpeg $file (@('-f', 'lavfi', '-i', $pattern, '-f', 'lavfi', '-i', $surround) + $movies[$file])
}
foreach ($file in $recordings.Keys) {
    Invoke-FFmpeg $file (@('-f', 'lavfi', '-i', $pattern, '-f', 'lavfi', '-i', $tone) + $recordings[$file])
}
Invoke-FFmpeg 'locked.mp4' $locked
Invoke-FFmpeg 'movie-long.flv' $longMovie
Invoke-FFmpeg 'two-programs.ts' $twoPrograms
Invoke-FFmpeg 'hevc-untimed.hevc' $untimed
