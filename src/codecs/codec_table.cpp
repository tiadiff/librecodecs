#include "pch.h"

#include "codecs/codec_table.h"
#include "common/guids.h"

#include <ks.h>
#include <ksmedia.h>

namespace lc
{
namespace
{

constexpr auto Video = MediaKind::Video;
constexpr auto Audio = MediaKind::Audio;

// {3F40F4F0-5622-4FF8-B6D8-A17A584BEE5E} MFVideoFormat_H264_ES
constexpr GUID kH264ElementaryStream = {0x3f40f4f0, 0x5622, 0x4ff8, 0xb6, 0xd8, 0xa1, 0x7a, 0x58, 0x4b, 0xee, 0x5e};
// {E06D8026-DB46-11CF-B4D1-00805F6CBBEA} MEDIASUBTYPE_MPEG2_VIDEO, also MFVideoFormat_MPEG2
constexpr GUID kMpeg2Video = {0xe06d8026, 0xdb46, 0x11cf, 0xb4, 0xd1, 0x00, 0x80, 0x5f, 0x6c, 0xbb, 0xea};
// BI_RLE8 and BI_RLE4 as subtypes
constexpr GUID kRle8 = {1, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
constexpr GUID kRle4 = {2, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
// Some AVI files with MPEG have these instead of characters.
constexpr GUID kMpeg1InAvi = {0x10000001, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
constexpr GUID kMpeg2InAvi = {0x10000002, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
constexpr GUID kMpeg4InAvi = {0x10000004, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
// {E06D8032-DB46-11CF-B4D1-00805F6CBBEA} MEDIASUBTYPE_DVD_LPCM_AUDIO
constexpr GUID kDvdPcm = {0xe06d8032, 0xdb46, 0x11cf, 0xb4, 0xd1, 0x00, 0x80, 0x5f, 0x6c, 0xbb, 0xea};
// {EB27CEC4-163E-4CA3-8B74-8E25F91B517E} MEDIASUBTYPE_DOLBY_TRUEHD
constexpr GUID kDolbyTrueHd = {0xeb27cec4, 0x163e, 0x4ca3, 0x8b, 0x74, 0x8e, 0x25, 0xf9, 0x1b, 0x51, 0x7e};

// One row of the table. The identifiers are given in the notation of the place they come from:
//   riff        four-character codes of AVI files, which are also the usual Media Foundation subtypes
//   riffStream  the same, for subtypes that deliver an unparsed elementary stream
//   mp4         sample entries of MP4/MOV files. The MP4 source of Windows exposes the ones it does not
//               know with the base GUID MFMPEG4Format_Base and the characters in the opposite order
//   waveTags    WAVE_FORMAT_* tags
//   guids       identifiers that follow no pattern
// Codes are exactly four characters and separated by '|'.
struct Row
{
    Codec codec;
    Framing framing = Framing::Units;
    std::string_view riff = {};
    std::string_view riffStream = {};
    std::string_view mp4 = {};
    std::vector<uint16_t> waveTags = {};
    std::vector<GUID> guids = {};
};

const std::vector<Row>& Rows()
{
    // clang-format off
    static const std::vector<Row> rows = {
        // --- Current delivery formats ---------------------------------------------------------------
        {.codec = {"hevc", "HEVC (H.265)", Video, AV_CODEC_ID_HEVC, false},
         .riff = "HEVC|H265|hevc|hvc1|hev1|HVC1|HEV1|x265",
         .riffStream = "HEVS",
         .mp4 = "hvc1|hev1|dvhe|dvh1"},
        {.codec = {"av1", "AV1", Video, AV_CODEC_ID_AV1, false}, .riff = "AV01|av01", .mp4 = "av01|dav1"},
        {.codec = {"vp9", "VP9", Video, AV_CODEC_ID_VP9, false}, .riff = "VP90|vp09", .mp4 = "vp09"},
        {.codec = {"vp8", "VP8", Video, AV_CODEC_ID_VP8, false}, .riff = "VP80|vp08", .mp4 = "vp08"},
        {.codec = {"vvc", "VVC (H.266)", Video, AV_CODEC_ID_VVC, false},
         .riff = "VVC1|H266|vvc1|vvi1",
         .mp4 = "vvc1|vvi1"},

        // --- MPEG and H.26x family ------------------------------------------------------------------
        {.codec = {"mpeg2", "MPEG-2", Video, AV_CODEC_ID_MPEG2VIDEO, true},
         .framing = Framing::Stream,
         .riff = "mpg2|MPG2|MPEG|mp2v|PIM2|VCR2|MMES|LMP2|slif|EM2V|DVR |M701|M702|M703|M704|M705|mpgv",
         .mp4 = "mp2v|m2v1|hdv1|hdv2|hdv3|hdv4|hdv5|hdv6|hdv7|hdv8|hdv9|hdva|mx5n|mx5p|mx4n|mx4p|mx3n|mx3p|"
                "xd51|xd54|xd55|xd59|xd5a|xd5b|xd5c|xd5d|xd5e|xd5f|xdv1|xdv2|xdv3|xdv4|xdv5|xdv6|xdv7|xdv8|"
                "xdv9|xdva|xdvb|xdvc|xdvd|xdve|xdvf|xdhd|xdh2|AVmp",
         .guids = {kMpeg2Video, kMpeg2InAvi}},
        {.codec = {"mpeg1", "MPEG-1", Video, AV_CODEC_ID_MPEG1VIDEO, false},
         .framing = Framing::Stream,
         .riff = "MPG1|mpg1|PIM1|BW10|XMPG",
         .mp4 = "m1v |m1v1|mpeg|mp1v",
         .guids = {kMpeg1InAvi}},
        {.codec = {"h264", "H.264 (AVC)", Video, AV_CODEC_ID_H264, true},
         .riff = "H264|h264|X264|x264|avc1|AVC1|DAVC|VSSH|SMV2|Q264|V264|GAVC|UMSV|tshd|INMC",
         .mp4 = "avc1|avc2|avc3|avc4|ai5p|ai5q|ai52|ai53|ai55|ai56|ai1p|ai1q|ai12|ai13|ai15|ai16|aivx|AVin|rv64|"
                "xalg|avlg|dva1|dvav",
         .guids = {}},
        // The decoder of Windows leaves most of the pictures black when FFmpeg has made the file and used B-frames.
        {.codec = {"mpeg4", "MPEG-4 Part 2 (DivX, Xvid)", Video, AV_CODEC_ID_MPEG4, true, Rank::First},
         .riff = "MP4V|mp4v|XVID|xvid|DIVX|divx|DX50|dx50|FMP4|MP4S|M4S2|3IV2|3iv2|3IVX|RMP4|SEDG|WV1F|SMP4|"
                 "PM4V|DXGM|BLZ0|UMP4|XVIX|HDX4|DIV1|div1|ZMP4|WAWV|FFDS|FVFW|DCOD|MVXM|VIDM|M4T3|GEOX|GEOV|G264|"
                 "DM4V|DMK2|DYM4|DIGI|EPHV|EM4A|M4CC|SN40|VSPX|ULDX|SIPP|SM4V|DreX|QMP4|PLV1|GLV4|GMP4|MNM4|GTM4",
         .mp4 = "XVID|DIVX|3IV2",
         .guids = {kMpeg4InAvi}},
        {.codec = {"msmpeg4v3", "Microsoft MPEG-4 v3 (DivX 3)", Video, AV_CODEC_ID_MSMPEG4V3, false},
         .riff = "MP43|mp43|DIV3|div3|DIV4|div4|DIV5|DIV6|MPG3|AP41|COL0|COL1|DVX3",
         .mp4 = "3IVD"},
        {.codec = {"msmpeg4v2", "Microsoft MPEG-4 v2", Video, AV_CODEC_ID_MSMPEG4V2, false},
         .riff = "MP42|mp42|DIV2|div2"},
        {.codec = {"msmpeg4v1", "Microsoft MPEG-4 v1", Video, AV_CODEC_ID_MSMPEG4V1, false},
         .riff = "MPG4|mpg4|MP41"},
        // The one of Windows accepts the newer kinds, and never delivers a picture of them.
        {.codec = {"h263", "H.263", Video, AV_CODEC_ID_H263, false, Rank::First},
         .riff = "H263|h263|U263|X263|T263|L263|M263|VX1K|lsvm|ZyGo|VSM4",
         .mp4 = "h263|H263|s263"},
        {.codec = {"h263p", "H.263+", Video, AV_CODEC_ID_H263P, false}},
        {.codec = {"h263i", "Intel H.263", Video, AV_CODEC_ID_H263I, false}, .riff = "I263|i263"},
        {.codec = {"h261", "H.261", Video, AV_CODEC_ID_H261, false}, .riff = "H261|h261"},
        {.codec = {"cavs", "AVS", Video, AV_CODEC_ID_CAVS, true}, .riff = "CAVS", .mp4 = "avs2"},
        // Windows knows it, but not when the headers are written in another way than its own encoder does it.
        {.codec = {"vc1", "VC-1 (Blu-ray, Windows Media)", Video, AV_CODEC_ID_VC1, true, Rank::Reserve},
         .riff = "WVC1|wvc1|WMVA|wmva"},

        // --- Production and archival formats ---------------------------------------------------------
        {.codec = {"prores", "Apple ProRes", Video, AV_CODEC_ID_PRORES, true},
         .riff = "apch|apcn|apcs|apco|ap4h|ap4x",
         .mp4 = "apch|apcn|apcs|apco|ap4h|ap4x"},
        {.codec = {"dnxhd", "Avid DNxHD / DNxHR", Video, AV_CODEC_ID_DNXHD, true},
         .riff = "AVdn|AVdh",
         .mp4 = "AVdn|AVdh"},
        {.codec = {"cineform", "GoPro CineForm", Video, AV_CODEC_ID_CFHD, true}, .riff = "CFHD", .mp4 = "CFHD"},
        {.codec = {"apv", "APV", Video, AV_CODEC_ID_APV, false}, .riff = "APV |apv1", .mp4 = "apv1"},
        {.codec = {"ffv1", "FFV1", Video, AV_CODEC_ID_FFV1, true}, .riff = "FFV1|ffv1", .mp4 = "FFV1"},
        {.codec = {"huffyuv", "HuffYUV", Video, AV_CODEC_ID_HUFFYUV, true}, .riff = "HFYU|hfyu"},
        {.codec = {"ffvhuff", "FFmpeg HuffYUV", Video, AV_CODEC_ID_FFVHUFF, true}, .riff = "FFVH"},
        {.codec = {"utvideo", "Ut Video", Video, AV_CODEC_ID_UTVIDEO, true},
         .riff = "ULRA|ULRG|ULY0|ULY2|ULY4|ULH0|ULH2|ULH4|UQY0|UQY2|UQRA|UQRG|UMY2|UMH2|UMY4|UMH4|UMRA|UMRG"},
        {.codec = {"magicyuv", "MagicYUV", Video, AV_CODEC_ID_MAGICYUV, true},
         .riff = "MAGY|M8RG|M8RA|M8G0|M8Y0|M8Y2|M8Y4|M8YA|M0RA|M0RG|M0G0|M0Y0|M0Y2|M0Y4|M2RA|M2RG|M4RA|M4RG",
         .mp4 = "M8RG|M8RA|M8G0|M8Y0|M8Y2|M8Y4|M8YA|M0RA|M0RG|M0G0|M0Y0|M0Y2|M0Y4|M2RA|M2RG|M4RA|M4RG"},
        {.codec = {"lagarith", "Lagarith", Video, AV_CODEC_ID_LAGARITH, true}, .riff = "LAGS|lags"},
        {.codec = {"hqx", "Canopus HQX", Video, AV_CODEC_ID_HQX, true}, .riff = "CHQX"},
        {.codec = {"hq_hqa", "Canopus HQ/HQA", Video, AV_CODEC_ID_HQ_HQA, true}, .riff = "CUVC"},
        {.codec = {"jpeg2000", "JPEG 2000", Video, AV_CODEC_ID_JPEG2000, true},
         .riff = "MJ2C|mjp2|LJ2C|LJ2K|IPJ2|AVj2",
         .mp4 = "mjp2"},
        {.codec = {"dv", "DV, DVCPRO, DVCPRO HD", Video, AV_CODEC_ID_DVVIDEO, true},
         .riff = "dvsd|DVSD|dvhd|dvsl|dv25|dv50|dvh1|dvc |dvcs|dvis|pdvc|cdvc|CDVH|CDV5|SL25|SLDV",
         // Not "dvh1": in MP4 files that is HEVC with Dolby Vision.
         .mp4 = "dvc |dvcp|dvpp|dvlp|dvl |dv5p|dv5n|AVdv|AVd1|dvhq|dvhp|dvh2|dvh3|dvh4|dvh5|dvh6"},
        {.codec = {"hap", "Hap", Video, AV_CODEC_ID_HAP, false},
         .riff = "Hap1|Hap5|HapY|HapA|HapM",
         .mp4 = "Hap1|Hap5|HapY|HapA|HapM"},
        {.codec = {"aic", "Apple Intermediate Codec", Video, AV_CODEC_ID_AIC, true}, .riff = "AICV", .mp4 = "icod"},
        {.codec = {"speedhq", "NewTek SpeedHQ", Video, AV_CODEC_ID_SPEEDHQ, true},
         .riff = "SHQ0|SHQ1|SHQ2|SHQ3|SHQ4|SHQ5|SHQ7|SHQ9"},
        {.codec = {"mjpeg", "Motion JPEG", Video, AV_CODEC_ID_MJPEG, true},
         .riff = "MJPG|mjpg|LJPG|JPGL|AVRn|ACDV|IJPG|CJPG|jpeg|mjpa|dmb1|MSC2|JR24|QIVG|SLMJ|IJLV|MVJP|AVI1|AVI2|"
                 "MTSJ|ZJPG|MMJP",
         .mp4 = "jpeg|mjpa|AVDJ|AVRn|dmb1"},
        {.codec = {"mjpegb", "Motion JPEG B", Video, AV_CODEC_ID_MJPEGB, true}, .mp4 = "mjpb"},
        {.codec = {"png", "PNG", Video, AV_CODEC_ID_PNG, false}, .riff = "MPNG|PNG1|png ", .mp4 = "png "},
        {.codec = {"v210", "Uncompressed 4:2:2 10-bit", Video, AV_CODEC_ID_V210, true}, .riff = "v210|C210", .mp4 = "v210|bxy2"},
        {.codec = {"r210", "Uncompressed RGB 10-bit", Video, AV_CODEC_ID_R210, true}, .riff = "r210", .mp4 = "r210"},
        {.codec = {"r10k", "AJA Kona RGB 10-bit", Video, AV_CODEC_ID_R10K, true}, .riff = "R10k", .mp4 = "R10k|R10g"},
        {.codec = {"rawvideo", "Uncompressed video", Video, AV_CODEC_ID_RAWVIDEO, true}},

        // --- Formats of the web and of the CD-ROM era ------------------------------------------------
        {.codec = {"theora", "Theora", Video, AV_CODEC_ID_THEORA, false}, .riff = "theo|THEO"},
        {.codec = {"vp7", "On2 VP7", Video, AV_CODEC_ID_VP7, false}, .riff = "VP70|VP71"},
        {.codec = {"vp6", "On2 VP6", Video, AV_CODEC_ID_VP6, false}, .riff = "VP60|VP61|VP62", .mp4 = "VP60|VP61|VP62"},
        {.codec = {"vp6f", "On2 VP6 (Flash)", Video, AV_CODEC_ID_VP6F, false}, .riff = "VP6F|FLV4", .mp4 = "VP6F"},
        {.codec = {"vp6a", "On2 VP6 with alpha (Flash)", Video, AV_CODEC_ID_VP6A, false}, .riff = "VP6A", .mp4 = "VP6A"},
        {.codec = {"vp5", "On2 VP5", Video, AV_CODEC_ID_VP5, false}, .riff = "VP50"},
        {.codec = {"vp4", "On2 VP4", Video, AV_CODEC_ID_VP4, false}, .riff = "VP40"},
        {.codec = {"vp3", "On2 VP3", Video, AV_CODEC_ID_VP3, false}, .riff = "VP30|VP31", .mp4 = "VP31"},
        {.codec = {"flv1", "Sorenson Spark (Flash)", Video, AV_CODEC_ID_FLV1, false}, .riff = "FLV1|S263"},
        {.codec = {"amv", "AMV (portable players)", Video, AV_CODEC_ID_AMV, false}, .riff = "AMVF"},
        {.codec = {"sp5x", "Sunplus JPEG (digital cameras)", Video, AV_CODEC_ID_SP5X, false}, .riff = "SP54"},
        {.codec = {"flashsv", "Flash Screen Video", Video, AV_CODEC_ID_FLASHSV, false}, .riff = "FSV1"},
        {.codec = {"flashsv2", "Flash Screen Video 2", Video, AV_CODEC_ID_FLASHSV2, false}, .riff = "FSV2"},
        {.codec = {"rv60", "RealVideo 11", Video, AV_CODEC_ID_RV60, false}, .riff = "RV60"},
        {.codec = {"rv40", "RealVideo 9/10", Video, AV_CODEC_ID_RV40, false}, .riff = "RV40"},
        {.codec = {"rv30", "RealVideo 8", Video, AV_CODEC_ID_RV30, false}, .riff = "RV30"},
        {.codec = {"rv20", "RealVideo G2", Video, AV_CODEC_ID_RV20, false}, .riff = "RV20|RVTR"},
        {.codec = {"rv10", "RealVideo 1", Video, AV_CODEC_ID_RV10, false}, .riff = "RV10|RV13"},
        {.codec = {"svq3", "Sorenson Video 3", Video, AV_CODEC_ID_SVQ3, false}, .riff = "SVQ3", .mp4 = "SVQ3"},
        {.codec = {"svq1", "Sorenson Video 1", Video, AV_CODEC_ID_SVQ1, false}, .riff = "SVQ1|svq1", .mp4 = "SVQ1|svq1|svqi"},
        {.codec = {"qtrle", "QuickTime Animation", Video, AV_CODEC_ID_QTRLE, false}, .mp4 = "rle "},
        {.codec = {"rpza", "QuickTime Video", Video, AV_CODEC_ID_RPZA, false}, .riff = "rpza|RPZA|azpr", .mp4 = "rpza"},
        {.codec = {"smc", "QuickTime Graphics", Video, AV_CODEC_ID_SMC, false}, .mp4 = "smc "},
        {.codec = {"cinepak", "Cinepak", Video, AV_CODEC_ID_CINEPAK, false}, .riff = "cvid|CVID", .mp4 = "cvid"},
        {.codec = {"indeo5", "Intel Indeo 5", Video, AV_CODEC_ID_INDEO5, false}, .riff = "IV50|iv50"},
        {.codec = {"indeo4", "Intel Indeo 4", Video, AV_CODEC_ID_INDEO4, false}, .riff = "IV41|iv41"},
        {.codec = {"indeo3", "Intel Indeo 3", Video, AV_CODEC_ID_INDEO3, false}, .riff = "IV31|iv31|IV32|iv32", .mp4 = "IV31|IV32"},
        {.codec = {"indeo2", "Intel Indeo 2", Video, AV_CODEC_ID_INDEO2, false}, .riff = "RT21"},
        // The AVI source of Windows says CRAN instead of CRAM when there are 16 bits.
        {.codec = {"msvideo1", "Microsoft Video 1", Video, AV_CODEC_ID_MSVIDEO1, false},
         .riff = "MSVC|msvc|CRAM|cram|CRAN|WHAM|wham"},
        {.codec = {"msrle", "Microsoft RLE", Video, AV_CODEC_ID_MSRLE, false}, .riff = "mrle", .guids = {kRle8, kRle4}},
        {.codec = {"tscc", "TechSmith Screen Capture", Video, AV_CODEC_ID_TSCC, false}, .riff = "tscc|TSCC"},
        {.codec = {"tscc2", "TechSmith Screen Codec 2", Video, AV_CODEC_ID_TSCC2, false}, .riff = "tsc2|TSC2", .mp4 = "tsc2"},
        {.codec = {"zmbv", "DOSBox Capture", Video, AV_CODEC_ID_ZMBV, false}, .riff = "ZMBV"},
        {.codec = {"camstudio", "CamStudio", Video, AV_CODEC_ID_CSCD, false}, .riff = "CSCD"},
        {.codec = {"fraps", "Fraps", Video, AV_CODEC_ID_FRAPS, false}, .riff = "FPS1"},

        // --- Surround sound --------------------------------------------------------------------------
        {.codec = {"ac3", "Dolby Digital (AC-3)", Audio, AV_CODEC_ID_AC3},
         .framing = Framing::Stream,
         .waveTags = {WAVE_FORMAT_DVM},
         .guids = {MFAudioFormat_Dolby_AC3}},
        {.codec = {"eac3", "Dolby Digital Plus (E-AC-3)", Audio, AV_CODEC_ID_EAC3},
         .framing = Framing::Stream,
         .guids = {MFAudioFormat_Dolby_DDPlus}},
        {.codec = {"truehd", "Dolby TrueHD", Audio, AV_CODEC_ID_TRUEHD},
         .framing = Framing::Stream,
         .guids = {kDolbyTrueHd}},
        {.codec = {"mlp", "Meridian Lossless Packing", Audio, AV_CODEC_ID_MLP}, .framing = Framing::Stream},
        {.codec = {"dts", "DTS, DTS-HD", Audio, AV_CODEC_ID_DTS},
         .framing = Framing::Stream,
         .waveTags = {WAVE_FORMAT_DTS, 0x2001},
         .guids = {MFAudioFormat_DTS_HD, MFAudioFormat_DTS_RAW, MFAudioFormat_DTS_XLL, MFAudioFormat_DTS_LBR}},

        // --- General purpose audio -------------------------------------------------------------------
        {.codec = {"vorbis", "Vorbis", Audio, AV_CODEC_ID_VORBIS}, .waveTags = {0x566f}, .guids = {MFAudioFormat_Vorbis}},
        // The decoder of Windows knows mono and stereo.
        {.codec = {"opus", "Opus", Audio, AV_CODEC_ID_OPUS, false, Rank::First}, .waveTags = {WAVE_FORMAT_OPUS}},
        {.codec = {"flac", "FLAC", Audio, AV_CODEC_ID_FLAC}, .mp4 = "fLaC", .waveTags = {WAVE_FORMAT_FLAC}},
        {.codec = {"alac", "Apple Lossless", Audio, AV_CODEC_ID_ALAC}, .mp4 = "alac", .waveTags = {WAVE_FORMAT_ALAC}},
        {.codec = {"aac", "AAC", Audio, AV_CODEC_ID_AAC, false, Rank::Reserve},
         .waveTags = {WAVE_FORMAT_MPEG_HEAAC, WAVE_FORMAT_RAW_AAC1, WAVE_FORMAT_FAAD_AAC, WAVE_FORMAT_DIVIO_MPEG4_AAC,
                      WAVE_FORMAT_MPEG4_AAC}},
        {.codec = {"aac_latm", "AAC LATM", Audio, AV_CODEC_ID_AAC_LATM},
         .framing = Framing::Stream,
         .waveTags = {WAVE_FORMAT_MPEG_LOAS}},
        {.codec = {"mp3", "MP3", Audio, AV_CODEC_ID_MP3}, .framing = Framing::Stream, .waveTags = {WAVE_FORMAT_MPEGLAYER3}},
        {.codec = {"mp2", "MPEG Audio Layer II", Audio, AV_CODEC_ID_MP2}, .framing = Framing::Stream, .waveTags = {WAVE_FORMAT_MPEG}},
        {.codec = {"mp1", "MPEG Audio Layer I", Audio, AV_CODEC_ID_MP1}, .framing = Framing::Stream},

        // --- Lossless and audiophile audio -----------------------------------------------------------
        {.codec = {"ape", "Monkey's Audio", Audio, AV_CODEC_ID_APE}},
        {.codec = {"wavpack", "WavPack", Audio, AV_CODEC_ID_WAVPACK}, .waveTags = {0x5756}},
        {.codec = {"tta", "True Audio", Audio, AV_CODEC_ID_TTA}, .waveTags = {0x77a1}},
        {.codec = {"tak", "TAK", Audio, AV_CODEC_ID_TAK}},
        {.codec = {"musepack8", "Musepack SV8", Audio, AV_CODEC_ID_MUSEPACK8}},
        {.codec = {"musepack7", "Musepack SV7", Audio, AV_CODEC_ID_MUSEPACK7}},
        {.codec = {"shorten", "Shorten", Audio, AV_CODEC_ID_SHORTEN}},
        {.codec = {"als", "MPEG-4 ALS", Audio, AV_CODEC_ID_MP4ALS}},
        {.codec = {"dst", "DST (Super Audio CD)", Audio, AV_CODEC_ID_DST}},
        {.codec = {"dsd_lsbf", "DSD", Audio, AV_CODEC_ID_DSD_LSBF}},
        {.codec = {"dsd_msbf", "DSD (most significant bit first)", Audio, AV_CODEC_ID_DSD_MSBF}},
        {.codec = {"dsd_lsbf_planar", "DSD (planar)", Audio, AV_CODEC_ID_DSD_LSBF_PLANAR}},
        {.codec = {"dsd_msbf_planar", "DSD (planar, most significant bit first)", Audio, AV_CODEC_ID_DSD_MSBF_PLANAR}},

        // --- RealMedia, QuickTime, MiniDisc ----------------------------------------------------------
        {.codec = {"cook", "RealAudio Cook", Audio, AV_CODEC_ID_COOK}},
        {.codec = {"sipr", "RealAudio SIPR", Audio, AV_CODEC_ID_SIPR}},
        {.codec = {"ra_288", "RealAudio 2", Audio, AV_CODEC_ID_RA_288}},
        {.codec = {"ra_144", "RealAudio 1", Audio, AV_CODEC_ID_RA_144}},
        {.codec = {"ralf", "RealAudio Lossless", Audio, AV_CODEC_ID_RALF}},
        {.codec = {"qdm2", "QDesign Music 2", Audio, AV_CODEC_ID_QDM2}, .mp4 = "QDM2"},
        {.codec = {"qdmc", "QDesign Music", Audio, AV_CODEC_ID_QDMC}, .mp4 = "QDMC"},
        {.codec = {"atrac1", "ATRAC1", Audio, AV_CODEC_ID_ATRAC1}},
        {.codec = {"atrac3", "ATRAC3", Audio, AV_CODEC_ID_ATRAC3}, .waveTags = {0x0270}},
        {.codec = {"atrac3al", "ATRAC3 Advanced Lossless", Audio, AV_CODEC_ID_ATRAC3AL}},
        {.codec = {"atrac3p", "ATRAC3+", Audio, AV_CODEC_ID_ATRAC3P}},
        {.codec = {"atrac3pal", "ATRAC3+ Advanced Lossless", Audio, AV_CODEC_ID_ATRAC3PAL}},

        // --- Speech ----------------------------------------------------------------------------------
        {.codec = {"speex", "Speex", Audio, AV_CODEC_ID_SPEEX}, .waveTags = {0xa109}},
        {.codec = {"nellymoser", "Nellymoser (Flash)", Audio, AV_CODEC_ID_NELLYMOSER}},
        {.codec = {"amrnb", "AMR narrowband", Audio, AV_CODEC_ID_AMR_NB}, .mp4 = "samr", .waveTags = {WAVE_FORMAT_AMR_NB}},
        {.codec = {"amrwb", "AMR wideband", Audio, AV_CODEC_ID_AMR_WB}, .mp4 = "sawb", .waveTags = {WAVE_FORMAT_AMR_WB}},
        {.codec = {"gsm", "GSM 06.10", Audio, AV_CODEC_ID_GSM}, .mp4 = "agsm"},
        {.codec = {"gsm_ms", "GSM 06.10 (Microsoft)", Audio, AV_CODEC_ID_GSM_MS, false, Rank::Reserve}, .waveTags = {WAVE_FORMAT_GSM610, WAVE_FORMAT_MSNAUDIO}},
        {.codec = {"g723_1", "G.723.1", Audio, AV_CODEC_ID_G723_1},
         .waveTags = {WAVE_FORMAT_MSG723, WAVE_FORMAT_VIVO_G723, WAVE_FORMAT_COMVERSE_INFOSYS_G723_1}},
        {.codec = {"g729", "G.729", Audio, AV_CODEC_ID_G729}, .waveTags = {WAVE_FORMAT_G729A, 0x2222, 0x729a}},
        {.codec = {"ilbc", "iLBC", Audio, AV_CODEC_ID_ILBC}},
        {.codec = {"qcelp", "QCELP", Audio, AV_CODEC_ID_QCELP}, .mp4 = "Qclp|Qclq|sqcp"},
        {.codec = {"truespeech", "DSP Group TrueSpeech", Audio, AV_CODEC_ID_TRUESPEECH}, .waveTags = {WAVE_FORMAT_DSPGROUP_TRUESPEECH}},

        // --- PCM and ADPCM in containers of other systems --------------------------------------------
        {.codec = {"pcm_alaw", "G.711 A-law", Audio, AV_CODEC_ID_PCM_ALAW, false, Rank::Reserve}, .waveTags = {WAVE_FORMAT_ALAW}},
        {.codec = {"pcm_mulaw", "G.711 mu-law", Audio, AV_CODEC_ID_PCM_MULAW, false, Rank::Reserve}, .waveTags = {WAVE_FORMAT_MULAW}},
        {.codec = {"pcm_bluray", "PCM (Blu-ray)", Audio, AV_CODEC_ID_PCM_BLURAY}},
        {.codec = {"pcm_dvd", "PCM (DVD)", Audio, AV_CODEC_ID_PCM_DVD}, .guids = {kDvdPcm}},
        {.codec = {"pcm_s8", "PCM 8-bit signed", Audio, AV_CODEC_ID_PCM_S8}},
        {.codec = {"pcm_u8", "PCM 8-bit", Audio, AV_CODEC_ID_PCM_U8}},
        // The two with names stand for any number of bits. We only take what others refuse, see IdentifyPcm().
        {.codec = {"pcm_s16le", "PCM 16-bit", Audio, AV_CODEC_ID_PCM_S16LE}, .guids = {MFAudioFormat_PCM}},
        {.codec = {"pcm_s16be", "PCM 16-bit big-endian", Audio, AV_CODEC_ID_PCM_S16BE}},
        {.codec = {"pcm_s16le_planar", "PCM 16-bit planar", Audio, AV_CODEC_ID_PCM_S16LE_PLANAR}},
        {.codec = {"pcm_s16be_planar", "PCM 16-bit planar big-endian", Audio, AV_CODEC_ID_PCM_S16BE_PLANAR}},
        {.codec = {"pcm_s24le", "PCM 24-bit", Audio, AV_CODEC_ID_PCM_S24LE}},
        {.codec = {"pcm_s24be", "PCM 24-bit big-endian", Audio, AV_CODEC_ID_PCM_S24BE}},
        {.codec = {"pcm_s24le_planar", "PCM 24-bit planar", Audio, AV_CODEC_ID_PCM_S24LE_PLANAR}},
        {.codec = {"pcm_s32le", "PCM 32-bit", Audio, AV_CODEC_ID_PCM_S32LE}},
        {.codec = {"pcm_s32be", "PCM 32-bit big-endian", Audio, AV_CODEC_ID_PCM_S32BE}},
        {.codec = {"pcm_s32le_planar", "PCM 32-bit planar", Audio, AV_CODEC_ID_PCM_S32LE_PLANAR}},
        {.codec = {"pcm_f32le", "PCM 32-bit float", Audio, AV_CODEC_ID_PCM_F32LE}, .guids = {MFAudioFormat_Float}},
        {.codec = {"pcm_f32be", "PCM 32-bit float big-endian", Audio, AV_CODEC_ID_PCM_F32BE}},
        {.codec = {"pcm_f64le", "PCM 64-bit float", Audio, AV_CODEC_ID_PCM_F64LE}},
        {.codec = {"pcm_f64be", "PCM 64-bit float big-endian", Audio, AV_CODEC_ID_PCM_F64BE}},
        {.codec = {"adpcm_ms", "Microsoft ADPCM", Audio, AV_CODEC_ID_ADPCM_MS, false, Rank::Reserve}, .waveTags = {WAVE_FORMAT_ADPCM}},
        {.codec = {"adpcm_ima_wav", "IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_WAV, false, Rank::Reserve}, .waveTags = {WAVE_FORMAT_IMA_ADPCM}},
        {.codec = {"adpcm_ima_qt", "IMA ADPCM (QuickTime)", Audio, AV_CODEC_ID_ADPCM_IMA_QT}, .mp4 = "ima4"},
        {.codec = {"adpcm_ima_amv", "IMA ADPCM (AMV)", Audio, AV_CODEC_ID_ADPCM_IMA_AMV}},
        {.codec = {"adpcm_swf", "Flash ADPCM", Audio, AV_CODEC_ID_ADPCM_SWF}},
        {.codec = {"adpcm_yamaha", "Yamaha ADPCM", Audio, AV_CODEC_ID_ADPCM_YAMAHA}, .waveTags = {WAVE_FORMAT_YAMAHA_ADPCM}},
        {.codec = {"adpcm_g722", "G.722", Audio, AV_CODEC_ID_ADPCM_G722}, .waveTags = {WAVE_FORMAT_G722_ADPCM, 0x028f}},
        {.codec = {"adpcm_g726", "G.726", Audio, AV_CODEC_ID_ADPCM_G726},
         .waveTags = {WAVE_FORMAT_G726_ADPCM, 0x0045, WAVE_FORMAT_G721_ADPCM, WAVE_FORMAT_G723_ADPCM}},
    };
    // clang-format on
    return rows;
}

GUID WithData1(GUID base, uint32_t data1) noexcept
{
    base.Data1 = data1;
    return base;
}

const GUID& PrivateBase(MediaKind kind) noexcept
{
    return kind == Video ? PrivateVideoFormat_Base : PrivateAudioFormat_Base;
}

uint32_t LittleEndianCode(std::string_view code) noexcept
{
    return MKTAG(code[0], code[1], code[2], code[3]);
}

uint32_t BigEndianCode(std::string_view code) noexcept
{
    return MKTAG(code[3], code[2], code[1], code[0]);
}

template <typename Visitor>
void ForEachCode(std::string_view codes, Visitor visit)
{
    for (size_t position = 0; position + 4 <= codes.size(); position += 5)
    {
        visit(codes.substr(position, 4));
    }
}

struct Table
{
    std::vector<Codec> codecs;
    std::vector<Subtype> subtypes; // grouped by codec, in the order of preference

    Table()
    {
        const auto& rows = Rows();
        codecs.reserve(rows.size()); // the subtypes point into this vector
        for (const Row& row : rows)
        {
            const Codec* codec = &codecs.emplace_back(row.codec);
            const auto add = [&](const GUID& guid, Framing framing) { subtypes.push_back({guid, codec, framing}); };

            for (const GUID& guid : row.guids)
            {
                add(guid, row.framing);
            }
            for (const uint16_t tag : row.waveTags)
            {
                add(WithData1(MFAudioFormat_Base, tag), row.framing);
            }
            ForEachCode(row.riff, [&](std::string_view code) {
                add(WithData1(MFVideoFormat_Base, LittleEndianCode(code)), row.framing);
            });
            ForEachCode(row.riffStream, [&](std::string_view code) {
                add(WithData1(MFVideoFormat_Base, LittleEndianCode(code)), Framing::Stream);
            });
            ForEachCode(row.mp4, [&](std::string_view code) {
                add(WithData1(MFMPEG4Format_Base, BigEndianCode(code)), row.framing);
            });
            if (row.codec.avCodecId == AV_CODEC_ID_H264)
            {
                add(kH264ElementaryStream, Framing::Stream);
            }
            if (row.codec.avCodecId == AV_CODEC_ID_AAC)
            {
                add(WithData1(MFAudioFormat_Base, WAVE_FORMAT_MPEG_ADTS_AAC), Framing::Stream);
            }

            const GUID& privateBase = PrivateBase(codec->kind);
            add(WithData1(privateBase, privateBase.Data1 + static_cast<uint32_t>(codec->avCodecId)), Framing::Units);
        }
    }
};

const Table& GetTable()
{
    static const Table table;
    return table;
}

} // namespace

std::span<const Codec> Codecs()
{
    return GetTable().codecs;
}

const Codec* FindCodec(std::string_view id) noexcept
{
    const auto& codecs = GetTable().codecs;
    const auto found = std::ranges::find(codecs, id, [](const Codec& codec) { return std::string_view(codec.id); });
    return found == codecs.end() ? nullptr : &*found;
}

const Codec* FindCodec(AVCodecID id) noexcept
{
    const auto& codecs = GetTable().codecs;
    const auto found = std::ranges::find(codecs, id, &Codec::avCodecId);
    return found == codecs.end() ? nullptr : &*found;
}

const Subtype* FindSubtype(MediaKind kind, const GUID& guid) noexcept
{
    for (const Subtype& subtype : GetTable().subtypes)
    {
        if (subtype.guid == guid && subtype.codec->kind == kind)
        {
            return &subtype;
        }
    }
    return nullptr;
}

std::vector<Subtype> SubtypesOf(const Codec& codec)
{
    std::vector<Subtype> result;
    for (const Subtype& subtype : GetTable().subtypes)
    {
        if (subtype.codec == &codec)
        {
            result.push_back(subtype);
        }
    }
    return result;
}

bool IsPrivate(const Subtype& subtype) noexcept
{
    return WithData1(PrivateBase(subtype.codec->kind), subtype.guid.Data1) == subtype.guid;
}

GUID PreferredSubtype(const Codec& codec) noexcept
{
    const auto& subtypes = GetTable().subtypes;
    const auto found = std::ranges::find(subtypes, &codec, &Subtype::codec);
    return found->guid;
}

} // namespace lc
