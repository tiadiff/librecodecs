# The only FFmpeg components LibreCodecs ships.
#
# The library is loaded into other people's processes (Explorer, browsers, media players) and parses
# untrusted files there, so everything that is not needed to *read* media is left out: no encoders,
# muxers, filters, devices, protocols or network code. Lists of other files (HLS, DASH, IMF, concat) are
# left out as well, because they open what somebody else names, and so are streams that do not say what
# they are, like raw video. Everything else that FFmpeg decodes itself is here, apart from a few formats of
# games that it only builds under the GPL (lgpl_gpl in its configure). All of it was tried with the samples
# of FFmpeg (https://fate-suite.ffmpeg.org), and with damaged ones; do the same with what you add. Formats
# that many people have need a sample in tests/media as well.

set(LC_VIDEO_DECODERS
    # Current delivery formats
    hevc av1 libdav1d libdav2d vvc vp9 vp8 vp7
    # MPEG and H.26x family
    mpeg1video mpeg2video mpeg4 msmpeg4v1 msmpeg4v2 msmpeg4v3
    h261 h263 h263i h263p h264 flv mjpeg mjpegb amv sp5x cavs
    # The third format of Blu-ray Discs. Windows knows it, but not in every kind of file.
    vc1
    # Production and archival formats
    prores dnxhd dnxuc cfhd ffv1 huffyuv ffvhuff utvideo magicyuv lagarith
    hq_hqa hqx v210 r210 r10k jpeg2000 png dvvideo hap aic speedhq apv rawvideo
    # Formats of the web and of the CD-ROM era
    theora vp3 vp4 vp5 vp6 vp6a vp6f flashsv flashsv2
    svq1 svq3 qtrle rpza smc cinepak indeo2 indeo3 indeo4 indeo5
    msrle msvideo1 tscc tscc2 zmbv cscd fraps
    rv10 rv20 rv30 rv40 rv60
    # Editing programs, capture cards and cameras of the past
    aasc asv1 asv2 aura aura2 avrn avrp avui cljr cllc clearvideo cyuv dirac dxtory dxv eightbps fic flic frwu
    hymt imm4 imm5 imm6 jpegls loco m101 media100 mimic mszh mv30 mvdv mvha mxpeg notchlc nuv pixlet
    prores_raw prosumer qdraw qpeg rtv1 sheervideo simbiosis_imx smvjpeg snow targa_y216 truemotion1
    truemotion2 truemotion2rt ulti v210x vble vcr1 vmix vqc wnv1 xl y41p ylc yuv4 zero12v zerocodec zlib
    # What screen recorders make
    agm arbc cdtoons fmvc g2m kgv1 lead lscr msa1 mscc mss1 mss2 mts2 mwsc rasc rscc scpr screenpresso srgc
    tdsc vmnc wcmv
    # Windows Media. Windows decodes it, but only in the files that it opens itself
    wmv1 wmv2 wmv3 wmv3image vc1image
    # Games, consoles and home computers
    anm argo avs bethsoftvid bfi bink bmv_video c93 cdgraphics cdxl dfa dsicinvideo dxa eacmv eamad eatgq
    eatgv eatqi escape124 escape130 fourxm gdv hnm4_video idcin iff_ilbm interplay_video ipu jv kmvc mdec
    mmvideo mobiclip motionpixels mvc1 mvc2 paf_video pdv rl2 roq sanm sga sgirle smacker thp tiertexseqvideo
    tmv vb vmdvideo vqa xan_wc3 xan_wc4 yop
)

set(LC_AUDIO_DECODERS
    # Surround formats used by films and broadcasts
    ac3 eac3 ac4 dca truehd mlp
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
    # Windows Media, as above
    wmav1 wmav2 wmapro wmalossless wmavoice
    # Broadcasts and the cinema
    s302m dolby_e dvaudio pcm_s24daud pcm_lxf pcm_dvda
    # More lossless formats
    apac bonk osq rka wavarc
    # Dictation machines, telephones and Bluetooth
    dss_sp dss_mixed ds2 evrc g728 misc4 metasound siren msnsiren sbc aptx aptx_hd dfpwm mp3adufloat mp3on4float
    # Older computers and players
    mace3 mace6 imc iac on2avc twinvq hcom eightsvx_exp eightsvx_fib acelp_kelvin ftr
    # Games and consoles
    atrac9 binkaudio_dct binkaudio_rdft bmv_audio dsicinaudio fastaudio hca interplay_acm paf_audio qoa
    smackaud vmdaudio ws_snd1 xma1 xma2 cbd2_dpcm derf_dpcm gremlin_dpcm interplay_dpcm roq_dpcm sdx2_dpcm
    sol_dpcm wady_dpcm xan_dpcm adpcm_4xm adpcm_adx adpcm_afc adpcm_agm adpcm_aica adpcm_argo
    adpcm_ct adpcm_dtk adpcm_ea adpcm_ea_maxis_xa adpcm_ea_r1 adpcm_ea_r2 adpcm_ea_r3 adpcm_ea_xas
    adpcm_g726le adpcm_ima_acorn adpcm_ima_alp adpcm_ima_apc adpcm_ima_apm adpcm_ima_citrix adpcm_ima_cunning
    adpcm_ima_dat4 adpcm_ima_dk3 adpcm_ima_dk4 adpcm_ima_ea_eacs adpcm_ima_ea_sead
    adpcm_ima_iss adpcm_ima_moflex adpcm_ima_mtf adpcm_ima_oki
    adpcm_ima_rad adpcm_ima_ssi adpcm_ima_smjpeg adpcm_ima_ws adpcm_ima_xbox adpcm_mtaf
    adpcm_psx adpcm_rhetorex adpcm_sanyo adpcm_sbpro_2 adpcm_sbpro_3 adpcm_sbpro_4
    adpcm_thp adpcm_thp_le adpcm_vima adpcm_xa adpcm_xmd adpcm_zork
    # The rest of PCM
    pcm_f16le pcm_f24le pcm_s8_planar pcm_s64le pcm_s64be pcm_sga pcm_u16le pcm_u16be pcm_u24le pcm_u24be
    pcm_u32le pcm_u32be pcm_vidc
)

# Subtitles that are pictures and that Windows does not know, from broadcasts and DVDs.
set(LC_SUBTITLE_DECODERS dvbsub dvdsub)

# Still pictures. The decoder for JPEG 2000 is among those for video, and the one for PPM reads the whole family.
set(LC_PICTURE_DECODERS
    targa qoi pcx ppm sgi sunrast dpx exr hdr
    alias_pix brender_pix cri dds fits gem gif jpegls msp2 pfm phm pgx photocd pictor ptx rw2 tiff vbn wbmp webp
    webp_anim xbm xface xpm xwd
)

# LibreCodecs uses the "d3d11va2" variants. The makefile of FFmpeg only compiles the shared code when the
# older "d3d11va" interface is enabled as well.
set(LC_HWACCELS
    hevc_d3d11va2 av1_d3d11va2 vp9_d3d11va2 mpeg2_d3d11va2 h264_d3d11va2 vc1_d3d11va2
    hevc_d3d11va av1_d3d11va vp9_d3d11va mpeg2_d3d11va h264_d3d11va vc1_d3d11va
)

set(LC_DEMUXERS
    # Containers
    matroska mov avi flv ogg mpegts mpegps mxf gxf rm nut nsv wtv dv ivf obu av1 av2
    # Elementary video streams
    hevc h264 vvc h261 h263 m4v mpegvideo mjpeg cavsvideo yuv4mpegpipe
    # Audio
    aac loas ac3 eac3 ac4 dts dtshd truehd mlp mp3 flac ape wv tta tak mpc mpc8 shorten
    aiff au caf wav w64 voc amr dsf iff oma qcp gsm
    # Cameras: surveillance, high speed, astronomy, webcams
    dhav hxvs ifv luodat mvr iv8 mxg nc ingenient mlv cine ser msnwc_tcp lmlm4
    # Television and editing
    asf pva ty lxf nuv simbiosis_imx mjpeg_2000 dnxhd dirac apv vc1 vc1t ivr kux
    # Music and speech
    aa act aea apac aptx aptx_hd avr bit bonk daud dfpwm dss ds2 epaf g722 g723_1 g728 g729 hcom iamf ilbc ircam
    nistsphere nsp osq pcm_alaw pcm_mulaw pvf qoa rka s337m sacd sbc sds sdx sln sox spdif vqf wavarc wsd wve
    xwma
    # Films of games, consoles and home computers
    anm avs bethsoftvid bfi bink bmv c93 cdg cdxl dfa dsicin dxa ea flic fourxm frm gdv hnm idcin ipmovie ipu
    jv kvag lvf mgsts mm mods moflex msp mtv mv mvi paf pdv pmp rl2 roq rpl segafilm sga siff smacker smjpeg
    smush str swf thp tiertexseq tmv usm vividas vivo vmd wc3 wsvqa xmv yop filmstrip
    # Sounds of games and consoles
    aax ace acm adp ads adx afc aix alp apc apm argo_asf argo_brp argo_cvg ast bfstm binka boa brstm dcstr
    derf ea_cdata fsb fwse genh hca iss laf mca mmf msf mtaf musx pp_bnk redspark rsd rso scd sdns sdr2 sol
    svag svs threedostr vag vpk wady wsaud xa xmd xvag
    # Music that consists of notes and instruments, and music from the consoles that they played themselves
    libopenmpt libgme
    # Pictures that consist of pieces, or of several pictures
    fits webp_anim
)

set(LC_PARSERS
    aac aac_latm ac3 ac4 amr av1 av2 cavsvideo cook dca dnxhd dvaudio dvbsub dvdsub ffv1 flac g723_1 g729 gsm
    h261 h263 h264 hevc jpeg2000 mjpeg mlp mpeg4video mpegaudio mpegvideo opus prores
    rv34 sipr tak vc1 vorbis vp3 vp8 vp9 vvc
    # For the formats of games, telephones and studios
    adx apv dirac dolby_e ftr ipu misc4 sbc xma
)

set(LC_BITSTREAM_FILTERS
    null extract_extradata aac_adtstoasc av1_frame_merge vp9_superframe_split
    h264_mp4toannexb hevc_mp4toannexb vvc_mp4toannexb mpeg4_unpack_bframes
)
