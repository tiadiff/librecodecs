# The only FFmpeg components LibreCodecs ships.
#
# The library is loaded into other people's processes (Explorer, browsers, media players) and parses
# untrusted files there, so everything that is not needed to *read* media is left out: no encoders,
# muxers, filters, devices, protocols or network code. Obscure game and screen-capture formats are
# excluded on purpose as well; add a decoder here only together with a test that exercises it.

set(LC_VIDEO_DECODERS
    # Current delivery formats
    hevc av1 libdav1d vvc vp9 vp8 vp7
    # MPEG and H.26x family
    mpeg1video mpeg2video mpeg4 msmpeg4v1 msmpeg4v2 msmpeg4v3
    h261 h263 h263i h263p h264 flv mjpeg mjpegb amv sp5x cavs
    # The third format of Blu-ray Discs. Windows knows it, but not in every kind of file.
    vc1
    # Production and archival formats
    prores dnxhd cfhd ffv1 huffyuv ffvhuff utvideo magicyuv lagarith
    hq_hqa hqx v210 r210 r10k jpeg2000 png dvvideo hap aic speedhq apv rawvideo
    # Formats of the web and of the CD-ROM era
    theora vp3 vp4 vp5 vp6 vp6a vp6f flashsv flashsv2
    svq1 svq3 qtrle rpza smc cinepak indeo2 indeo3 indeo4 indeo5
    msrle msvideo1 tscc tscc2 zmbv cscd fraps
    rv10 rv20 rv30 rv40 rv60
)

set(LC_AUDIO_DECODERS
    # Surround formats used by films and broadcasts
    ac3 eac3 dca truehd mlp
    # General purpose
    aac aac_latm mp1float mp2float mp3float opus vorbis flac alac
    # Lossless and audiophile
    ape wavpack tta tak mpc7 mpc8 shorten als
    dsd_lsbf dsd_msbf dsd_lsbf_planar dsd_msbf_planar dst
    # RealMedia, QuickTime, MiniDisc
    cook sipr ra_144 ra_288 ralf qdm2 qdmc atrac1 atrac3 atrac3al atrac3p atrac3pal
    # Speech
    amrnb amrwb speex nellymoser gsm gsm_ms g723_1 g729 ilbc qcelp truespeech
    # PCM and ADPCM
    pcm_alaw pcm_mulaw pcm_bluray pcm_dvd pcm_u8 pcm_s8
    pcm_s16le pcm_s16be pcm_s16le_planar pcm_s16be_planar
    pcm_s24le pcm_s24be pcm_s24le_planar pcm_s32le pcm_s32be pcm_s32le_planar
    pcm_f32le pcm_f32be pcm_f64le pcm_f64be
    adpcm_ima_wav adpcm_ima_qt adpcm_ima_amv adpcm_ms adpcm_swf adpcm_yamaha adpcm_g722 adpcm_g726
)

# Subtitles that are pictures and that Windows does not know, from broadcasts and DVDs.
set(LC_SUBTITLE_DECODERS dvbsub dvdsub)

# Still pictures. The decoder for JPEG 2000 is among those for video, and the one for PPM reads the whole family.
set(LC_PICTURE_DECODERS targa qoi pcx ppm sgi sunrast dpx exr hdr)

# LibreCodecs uses the "d3d11va2" variants. The makefile of FFmpeg only compiles the shared code when the
# older "d3d11va" interface is enabled as well.
set(LC_HWACCELS
    hevc_d3d11va2 av1_d3d11va2 vp9_d3d11va2 mpeg2_d3d11va2 h264_d3d11va2 vc1_d3d11va2
    hevc_d3d11va av1_d3d11va vp9_d3d11va mpeg2_d3d11va h264_d3d11va vc1_d3d11va
)

set(LC_DEMUXERS
    # Containers
    matroska mov avi flv ogg mpegts mpegps mxf gxf rm nut nsv wtv dv ivf obu av1
    # Elementary video streams
    hevc h264 vvc h261 h263 m4v mpegvideo mjpeg cavsvideo yuv4mpegpipe
    # Audio
    aac loas ac3 eac3 dts dtshd truehd mlp mp3 flac ape wv tta tak mpc mpc8 shorten
    aiff au caf wav w64 voc amr dsf iff oma qcp gsm
)

set(LC_PARSERS
    aac aac_latm ac3 amr av1 cavsvideo cook dca dnxhd dvaudio dvbsub dvdsub ffv1 flac g723_1 g729 gsm
    h261 h263 h264 hevc jpeg2000 mjpeg mlp mpeg4video mpegaudio mpegvideo opus prores
    rv34 sipr tak vc1 vorbis vp3 vp8 vp9 vvc
)

set(LC_BITSTREAM_FILTERS
    null extract_extradata aac_adtstoasc av1_frame_merge vp9_superframe_split
    h264_mp4toannexb hevc_mp4toannexb vvc_mp4toannexb mpeg4_unpack_bframes
)
