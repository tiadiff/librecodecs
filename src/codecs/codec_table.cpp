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
// MFAudioFormat_Dolby_AC4_V1 and _V2, and the same with headers of its own. Older versions of the SDK do not have them.
constexpr GUID kAc4V1 = {0x36b7927c, 0x3d87, 0x4a2a, 0x91, 0x96, 0xa2, 0x1a, 0xd9, 0xe9, 0x35, 0xe6};
constexpr GUID kAc4V2 = {0x7998b2a0, 0x17dd, 0x49b6, 0x8d, 0xfa, 0x9b, 0x27, 0x85, 0x52, 0xa2, 0xac};
constexpr GUID kAc4V1Stream = {0x9d8dccc6, 0xd156, 0x4fb8, 0x97, 0x9c, 0xa8, 0x5b, 0xe7, 0xd2, 0x1d, 0xfa};
constexpr GUID kAc4V2Stream = {0x7e58c9f9, 0xb070, 0x45f4, 0x8c, 0xcd, 0xa9, 0x9a, 0x04, 0x17, 0xc1, 0xac};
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
        {.codec = {"dnxuc", "Avid DNxUncompressed", Video, AV_CODEC_ID_DNXUC, true}},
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
        // The AVI source of Windows says CRAN instead of CRAM when there are 16 bits.
        {.codec = {"msvideo1", "Microsoft Video 1", Video, AV_CODEC_ID_MSVIDEO1, false},
         .riff = "MSVC|msvc|CRAM|cram|CRAN|WHAM|wham"},
        {.codec = {"msrle", "Microsoft RLE", Video, AV_CODEC_ID_MSRLE, false},
         .riff = "mrle", .mp4 = "WRLE", .guids = {kRle8, kRle4}},
        {.codec = {"tscc", "TechSmith Screen Capture", Video, AV_CODEC_ID_TSCC, false}, .riff = "tscc|TSCC"},
        {.codec = {"tscc2", "TechSmith Screen Codec 2", Video, AV_CODEC_ID_TSCC2, false}, .riff = "tsc2|TSC2", .mp4 = "tsc2"},
        {.codec = {"zmbv", "DOSBox Capture", Video, AV_CODEC_ID_ZMBV, false}, .riff = "ZMBV"},
        {.codec = {"camstudio", "CamStudio", Video, AV_CODEC_ID_CSCD, false}, .riff = "CSCD"},
        {.codec = {"fraps", "Fraps", Video, AV_CODEC_ID_FRAPS, false}, .riff = "FPS1"},

        // --- Windows Media, in files that Windows does not open itself -----------------------------------
        {.codec = {"wmv1", "Windows Media Video 7", Video, AV_CODEC_ID_WMV1, false, Rank::Reserve}, .riff = "WMV1"},
        {.codec = {"wmv2", "Windows Media Video 8", Video, AV_CODEC_ID_WMV2, false, Rank::Reserve},
         .riff = "WMV2|GXVE"},
        {.codec = {"wmv3", "Windows Media Video 9", Video, AV_CODEC_ID_WMV3, true, Rank::Reserve}, .riff = "WMV3"},
        {.codec = {"wmv3image", "Windows Media Video 9 Image", Video, AV_CODEC_ID_WMV3IMAGE, false, Rank::Reserve},
         .riff = "WMVP"},
        {.codec = {"vc1image", "Windows Media Video 9 Image v2", Video, AV_CODEC_ID_VC1IMAGE, false, Rank::Reserve},
         .riff = "WVP2"},

        // --- Surround sound --------------------------------------------------------------------------
        {.codec = {"ac3", "Dolby Digital (AC-3)", Audio, AV_CODEC_ID_AC3},
         .framing = Framing::Stream,
         .waveTags = {WAVE_FORMAT_DVM},
         .guids = {MFAudioFormat_Dolby_AC3}},
        {.codec = {"eac3", "Dolby Digital Plus (E-AC-3)", Audio, AV_CODEC_ID_EAC3},
         .framing = Framing::Stream,
         .guids = {MFAudioFormat_Dolby_DDPlus}},
        {.codec = {"ac4", "Dolby AC-4", Audio, AV_CODEC_ID_AC4},
         .mp4 = "ac-4",
         .waveTags = {0xac40},
         .guids = {kAc4V1, kAc4V2}},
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
        {.codec = {"sipr", "RealAudio SIPR, ACELP.net", Audio, AV_CODEC_ID_SIPR}, .waveTags = {0x0130}},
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

        // --- Windows Media, in files that Windows does not open itself -----------------------------------
        {.codec = {"wmav1", "Windows Media Audio 1", Audio, AV_CODEC_ID_WMAV1, false, Rank::Reserve},
         .waveTags = {0x0160}},
        {.codec = {"wmav2", "Windows Media Audio 2", Audio, AV_CODEC_ID_WMAV2, false, Rank::Reserve},
         .waveTags = {0x0161}},
        {.codec = {"wmapro", "Windows Media Audio 9 Professional", Audio, AV_CODEC_ID_WMAPRO, false, Rank::Reserve},
         .waveTags = {0x0162}},
        {.codec = {"wmalossless", "Windows Media Audio Lossless", Audio, AV_CODEC_ID_WMALOSSLESS, false, Rank::Reserve},
         .waveTags = {0x0163}},
        {.codec = {"wmavoice", "Windows Media Audio Voice", Audio, AV_CODEC_ID_WMAVOICE, false, Rank::Reserve},
         .waveTags = {0x000a}},
    };
    // clang-format on
    return rows;
}

// What there are not many files of, most of them old. Windows knows none of these.
const std::vector<Row>& RareRows()
{
    // clang-format off
    static const std::vector<Row> rows = {
        // --- What has only just begun --------------------------------------------------------------------
        {.codec = {"av2", "AV2", Video, AV_CODEC_ID_AV2, false}, .riff = "AV02|av02", .mp4 = "av02|au02"},

        // --- Editing programs, capture cards and cameras of the past -------------------------------------
        // The programs of Intel gave the pictures in AVI files a name of their own, and Windows does not see them.
        {.codec = {"indeo5", "Intel Indeo 5", Video, AV_CODEC_ID_INDEO5, false}, .riff = "IV50|iv50"},
        {.codec = {"indeo4", "Intel Indeo 4", Video, AV_CODEC_ID_INDEO4, false}, .riff = "IV41|iv41"},
        {.codec = {"indeo3", "Intel Indeo 3", Video, AV_CODEC_ID_INDEO3, false},
         .riff = "IV31|iv31|IV32|iv32", .mp4 = "IV31|IV32"},
        {.codec = {"indeo2", "Intel Indeo 2", Video, AV_CODEC_ID_INDEO2, false}, .riff = "RT21"},
        {.codec = {"aasc", "Autodesk RLE", Video, AV_CODEC_ID_AASC, false}, .riff = "AAS4|AASC"},
        {.codec = {"asv1", "ASUS V1", Video, AV_CODEC_ID_ASV1, false}, .riff = "ASV1"},
        {.codec = {"asv2", "ASUS V2", Video, AV_CODEC_ID_ASV2, false}, .riff = "ASV2"},
        {.codec = {"aura", "Auravision AURA", Video, AV_CODEC_ID_AURA, false}, .riff = "AURA"},
        {.codec = {"aura2", "Auravision Aura 2", Video, AV_CODEC_ID_AURA2, false}, .riff = "AUR2"},
        {.codec = {"avrn", "Avid uncompressed (AVI)", Video, AV_CODEC_ID_AVRN, true}},
        {.codec = {"avrp", "Avid RGB 10-bit", Video, AV_CODEC_ID_AVRP, false}, .mp4 = "AVrp|SUDS"},
        {.codec = {"avui", "Avid Meridien uncompressed", Video, AV_CODEC_ID_AVUI, true}, .mp4 = "AVUI"},
        {.codec = {"cljr", "Cirrus Logic AccuPak", Video, AV_CODEC_ID_CLJR, false}, .riff = "CLJR"},
        {.codec = {"cllc", "Canopus Lossless Codec", Video, AV_CODEC_ID_CLLC, true}, .riff = "CLLC"},
        {.codec = {"clearvideo", "ClearVideo", Video, AV_CODEC_ID_CLEARVIDEO, false}, .riff = "UCOD"},
        {.codec = {"cyuv", "Creative YUV", Video, AV_CODEC_ID_CYUV, false}, .riff = "CYUV"},
        {.codec = {"dirac", "Dirac, VC-2", Video, AV_CODEC_ID_DIRAC, true}, .riff = "drac", .mp4 = "drac"},
        {.codec = {"dxtory", "Dxtory", Video, AV_CODEC_ID_DXTORY, false}, .riff = "xtor"},
        {.codec = {"dxv", "Resolume DXV", Video, AV_CODEC_ID_DXV, false}, .mp4 = "DXD3|DXDI"},
        {.codec = {"8bps", "QuickTime Planar RGB", Video, AV_CODEC_ID_8BPS, false}, .mp4 = "8BPS"},
        {.codec = {"fic", "Mirillis FIC", Video, AV_CODEC_ID_FIC, false}, .riff = "FICV"},
        {.codec = {"flic", "Autodesk Animator (FLI, FLC)", Video, AV_CODEC_ID_FLIC, false},
         .riff = "AFLC", .mp4 = "flic"},
        {.codec = {"frwu", "Forward Uncompressed", Video, AV_CODEC_ID_FRWU, true}, .riff = "FRWU"},
        {.codec = {"hymt", "HuffYUV MT", Video, AV_CODEC_ID_HYMT, true}, .riff = "HYMT"},
        {.codec = {"imm4", "Infinity IMM4", Video, AV_CODEC_ID_IMM4, false}, .riff = "IMM4"},
        {.codec = {"imm5", "Infinity IMM5", Video, AV_CODEC_ID_IMM5, false}, .riff = "IMM5"},
        {.codec = {"imm6", "Infinity IMM6", Video, AV_CODEC_ID_IMM6, false}, .riff = "IMM6"},
        {.codec = {"jpegls", "JPEG-LS", Video, AV_CODEC_ID_JPEGLS, false}, .riff = "MJLS"},
        {.codec = {"loco", "LOCO", Video, AV_CODEC_ID_LOCO, false}, .riff = "LOCO"},
        {.codec = {"m101", "Matrox Uncompressed SD", Video, AV_CODEC_ID_M101, true}, .riff = "M101|M102"},
        {.codec = {"media100", "Media 100i", Video, AV_CODEC_ID_MEDIA100, true},
         .mp4 = "601N|601P|dtnt|dtNT|dtpa|dtPA"},
        {.codec = {"mimic", "Mimic", Video, AV_CODEC_ID_MIMIC, false}, .riff = "LM20"},
        {.codec = {"mszh", "LCL MSZH", Video, AV_CODEC_ID_MSZH, false}, .riff = "MSZH"},
        {.codec = {"mv30", "MidiVid 3.0", Video, AV_CODEC_ID_MV30, false}, .riff = "MV30"},
        {.codec = {"mvdv", "MidiVid VQ", Video, AV_CODEC_ID_MVDV, false}, .riff = "MVDV"},
        {.codec = {"mvha", "MidiVid Archive", Video, AV_CODEC_ID_MVHA, false}, .riff = "MVHA"},
        {.codec = {"mxpeg", "Mobotix MxPEG", Video, AV_CODEC_ID_MXPEG, false}},
        {.codec = {"notchlc", "NotchLC", Video, AV_CODEC_ID_NOTCHLC, false}, .riff = "nlc1", .mp4 = "nclc"},
        {.codec = {"nuv", "NuppelVideo", Video, AV_CODEC_ID_NUV, false}},
        {.codec = {"pixlet", "Apple Pixlet", Video, AV_CODEC_ID_PIXLET, true}, .mp4 = "pxlt"},
        {.codec = {"prores_raw", "Apple ProRes RAW", Video, AV_CODEC_ID_PRORES_RAW, true}, .mp4 = "aprn|aprh"},
        {.codec = {"prosumer", "Brooktree ProSumer", Video, AV_CODEC_ID_PROSUMER, true}, .riff = "BT20"},
        {.codec = {"qdraw", "Apple QuickDraw", Video, AV_CODEC_ID_QDRAW, false}, .mp4 = "qdrw"},
        {.codec = {"qpeg", "Q-team QPEG", Video, AV_CODEC_ID_QPEG, false}, .riff = "QPEG|Q1.0|Q1.1"},
        {.codec = {"rtv1", "RivaTuner Video", Video, AV_CODEC_ID_RTV1, false}, .riff = "RTV1"},
        {.codec = {"sheervideo", "SheerVideo", Video, AV_CODEC_ID_SHEERVIDEO, true},
         .mp4 = "Shr0|Shr1|Shr2|Shr3|Shr4|Shr5|Shr6|Shr7"},
        {.codec = {"simbiosis_imx", "Simbiosis Interactive IMX Video", Video, AV_CODEC_ID_SIMBIOSIS_IMX, false}},
        {.codec = {"smvjpeg", "Sigmatel Motion Video", Video, AV_CODEC_ID_SMVJPEG, false}},
        {.codec = {"snow", "Snow", Video, AV_CODEC_ID_SNOW, false}, .riff = "SNOW"},
        {.codec = {"targa_y216", "Pinnacle CineWave 16-bit", Video, AV_CODEC_ID_TARGA_Y216, true}, .mp4 = "Y216"},
        {.codec = {"truemotion1", "Duck TrueMotion 1.0", Video, AV_CODEC_ID_TRUEMOTION1, false}, .riff = "DUCK|PVEZ"},
        {.codec = {"truemotion2", "Duck TrueMotion 2.0", Video, AV_CODEC_ID_TRUEMOTION2, false}, .riff = "TM20"},
        {.codec = {"truemotion2rt", "Duck TrueMotion 2.0 Real Time", Video, AV_CODEC_ID_TRUEMOTION2RT, false},
         .riff = "TR20"},
        {.codec = {"ulti", "IBM UltiMotion", Video, AV_CODEC_ID_ULTI, false}, .riff = "ULTI"},
        {.codec = {"v210x", "Uncompressed 4:2:2 10-bit (Blackmagic)", Video, AV_CODEC_ID_V210X, true}},
        {.codec = {"vble", "VBLE", Video, AV_CODEC_ID_VBLE, true}, .riff = "VBLE"},
        {.codec = {"vcr1", "ATI VCR1", Video, AV_CODEC_ID_VCR1, false}, .riff = "VCR1"},
        {.codec = {"vmix", "vMix Video", Video, AV_CODEC_ID_VMIX, true}, .riff = "VMX1"},
        {.codec = {"vqc", "ViewQuest VQC", Video, AV_CODEC_ID_VQC, false}, .riff = "VQC1|VQC2"},
        {.codec = {"wnv1", "Winnov WNV1", Video, AV_CODEC_ID_WNV1, false}, .riff = "WNV1|YUV8"},
        {.codec = {"vixl", "Miro VideoXL", Video, AV_CODEC_ID_VIXL, false}, .riff = "VIXL"},
        {.codec = {"y41p", "Uncompressed 4:1:1 (Y41P)", Video, AV_CODEC_ID_Y41P, true}, .riff = "Y41P", .mp4 = "Y41P"},
        {.codec = {"ylc", "YUY2 Lossless Codec", Video, AV_CODEC_ID_YLC, true}, .riff = "YLC0"},
        {.codec = {"yuv4", "Uncompressed 4:2:0 (yuv4)", Video, AV_CODEC_ID_YUV4, true}, .riff = "yuv4", .mp4 = "yuv4"},
        {.codec = {"012v", "Uncompressed 4:2:2 10-bit (012v)", Video, AV_CODEC_ID_012V, true}, .riff = "012v|a12v"},
        {.codec = {"zerocodec", "ZeroCodec", Video, AV_CODEC_ID_ZEROCODEC, false}, .riff = "ZECO"},
        {.codec = {"zlib", "LCL ZLIB", Video, AV_CODEC_ID_ZLIB, false}, .riff = "ZLIB"},

        // --- Still pictures that QuickTime makes films of --------------------------------------------------
        {.codec = {"dpx", "DPX", Video, AV_CODEC_ID_DPX, false}, .mp4 = "dpx "},
        {.codec = {"exr", "OpenEXR", Video, AV_CODEC_ID_EXR, false}, .mp4 = "exr "},
        {.codec = {"gif", "GIF", Video, AV_CODEC_ID_GIF, false}, .mp4 = "gif "},
        {.codec = {"sgi", "SGI", Video, AV_CODEC_ID_SGI, false}, .mp4 = "sgi "},
        {.codec = {"targa", "Targa", Video, AV_CODEC_ID_TARGA, false}, .mp4 = "tga "},
        {.codec = {"tiff", "TIFF", Video, AV_CODEC_ID_TIFF, false}, .mp4 = "tiff"},

        // --- What screen recorders make ------------------------------------------------------------------
        {.codec = {"agm", "Amuse Graphics Movie", Video, AV_CODEC_ID_AGM, false},
         .riff = "AGM0|AGM1|AGM2|AGM3|AGM4|AGM5|AGM6|AGM7"},
        {.codec = {"arbc", "Gryphon's Anim Compressor", Video, AV_CODEC_ID_ARBC, false}, .riff = "ARBC"},
        {.codec = {"cdtoons", "CDToons", Video, AV_CODEC_ID_CDTOONS, false}, .mp4 = "QkBk"},
        {.codec = {"fmvc", "FM Screen Capture", Video, AV_CODEC_ID_FMVC, false}, .riff = "FMVC"},
        {.codec = {"g2m", "GoToMeeting", Video, AV_CODEC_ID_G2M, false}, .riff = "G2M2|G2M3|G2M4|G2M5"},
        {.codec = {"kgv1", "Kega Game Video", Video, AV_CODEC_ID_KGV1, false}, .riff = "KGV1"},
        {.codec = {"lead", "LEAD MCMP", Video, AV_CODEC_ID_LEAD, false}, .riff = "LEAD"},
        {.codec = {"lscr", "LEAD Screen Capture", Video, AV_CODEC_ID_LSCR, false}, .riff = "LSCR"},
        {.codec = {"msa1", "Microsoft ATC Screen", Video, AV_CODEC_ID_MSA1, false}, .riff = "MSA1"},
        {.codec = {"mscc", "Mandsoft Screen Capture", Video, AV_CODEC_ID_MSCC, false}, .riff = "MSCC"},
        {.codec = {"mss1", "Windows Media Screen 7", Video, AV_CODEC_ID_MSS1, false, Rank::Reserve}, .riff = "MSS1"},
        {.codec = {"mss2", "Windows Media Screen 9", Video, AV_CODEC_ID_MSS2, false, Rank::Reserve}, .riff = "MSS2"},
        {.codec = {"mts2", "Expression Encoder Screen", Video, AV_CODEC_ID_MTS2, false}, .riff = "MTS2"},
        {.codec = {"mwsc", "MatchWare Screen Capture", Video, AV_CODEC_ID_MWSC, false}, .riff = "MWSC"},
        {.codec = {"rasc", "RemotelyAnywhere Screen Capture", Video, AV_CODEC_ID_RASC, false}, .riff = "RASC"},
        {.codec = {"rscc", "Rsupport Screen Capture", Video, AV_CODEC_ID_RSCC, false}, .riff = "RSCC|ISCC"},
        {.codec = {"scpr", "ScreenPressor", Video, AV_CODEC_ID_SCPR, false}, .riff = "SCPR"},
        {.codec = {"screenpresso", "Screenpresso", Video, AV_CODEC_ID_SCREENPRESSO, false}, .riff = "SPV1"},
        {.codec = {"srgc", "Screen Recorder Gold", Video, AV_CODEC_ID_SRGC, false}, .riff = "SRGC"},
        {.codec = {"tdsc", "TDSC screen capture", Video, AV_CODEC_ID_TDSC, false}, .riff = "TDSC"},
        {.codec = {"vmnc", "VMware Screen", Video, AV_CODEC_ID_VMNC, false}, .riff = "VMnc"},
        {.codec = {"wcmv", "WinCAM Motion Video", Video, AV_CODEC_ID_WCMV, false}, .riff = "WCMV"},

        // --- Games, consoles and home computers ----------------------------------------------------------
        {.codec = {"anm", "Deluxe Paint Animation", Video, AV_CODEC_ID_ANM, false}},
        {.codec = {"argo", "Argonaut Games Video", Video, AV_CODEC_ID_ARGO, false}},
        {.codec = {"creatureshock", "Creature Shock video", Video, AV_CODEC_ID_AVS, false}},
        {.codec = {"bethsoftvid", "Bethesda VID", Video, AV_CODEC_ID_BETHSOFTVID, false}},
        {.codec = {"bfi", "Brute Force & Ignorance", Video, AV_CODEC_ID_BFI, false}},
        {.codec = {"bink", "Bink", Video, AV_CODEC_ID_BINKVIDEO, false}},
        {.codec = {"bmv_video", "Discworld II BMV", Video, AV_CODEC_ID_BMV_VIDEO, false}},
        {.codec = {"c93", "Interplay C93", Video, AV_CODEC_ID_C93, false}},
        {.codec = {"cdgraphics", "CD+Graphics (karaoke)", Video, AV_CODEC_ID_CDGRAPHICS, false}},
        {.codec = {"cdxl", "Commodore CDXL", Video, AV_CODEC_ID_CDXL, false}},
        {.codec = {"dfa", "Chronomaster DFA", Video, AV_CODEC_ID_DFA, false}},
        {.codec = {"dsicinvideo", "Delphine CIN", Video, AV_CODEC_ID_DSICINVIDEO, false}},
        {.codec = {"dxa", "ScummVM DXA", Video, AV_CODEC_ID_DXA, false}},
        {.codec = {"eacmv", "Electronic Arts CMV", Video, AV_CODEC_ID_CMV, false}},
        {.codec = {"eamad", "Electronic Arts MAD", Video, AV_CODEC_ID_MAD, false}},
        {.codec = {"eatgq", "Electronic Arts TGQ", Video, AV_CODEC_ID_TGQ, false}},
        {.codec = {"eatgv", "Electronic Arts TGV", Video, AV_CODEC_ID_TGV, false}},
        {.codec = {"eatqi", "Electronic Arts TQI", Video, AV_CODEC_ID_TQI, false}},
        {.codec = {"escape124", "Escape 124", Video, AV_CODEC_ID_ESCAPE124, false}},
        {.codec = {"escape130", "Escape 130", Video, AV_CODEC_ID_ESCAPE130, false}, .riff = "E130"},
        {.codec = {"4xm", "4X Movie", Video, AV_CODEC_ID_4XM, false}, .riff = "4XMV"},
        {.codec = {"gdv", "Gremlin Digital Video", Video, AV_CODEC_ID_GDV, false}},
        {.codec = {"hnm4", "Cryo HNM 4", Video, AV_CODEC_ID_HNM4_VIDEO, false}},
        {.codec = {"idcin", "id Quake II CIN", Video, AV_CODEC_ID_IDCIN, false}},
        {.codec = {"iff_ilbm", "Amiga IFF ANIM", Video, AV_CODEC_ID_IFF_ILBM, false}},
        {.codec = {"interplayvideo", "Interplay MVE", Video, AV_CODEC_ID_INTERPLAY_VIDEO, false}},
        {.codec = {"ipu", "PlayStation 2 IPU", Video, AV_CODEC_ID_IPU, false}},
        {.codec = {"jv", "Bitmap Brothers JV", Video, AV_CODEC_ID_JV, false}},
        {.codec = {"kmvc", "Karl Morton's video codec", Video, AV_CODEC_ID_KMVC, false}, .riff = "KMVC"},
        {.codec = {"mdec", "PlayStation MDEC", Video, AV_CODEC_ID_MDEC, false}},
        {.codec = {"mmvideo", "American Laser Games MM", Video, AV_CODEC_ID_MMVIDEO, false}},
        {.codec = {"mobiclip", "MobiClip", Video, AV_CODEC_ID_MOBICLIP, false}},
        {.codec = {"motionpixels", "Motion Pixels", Video, AV_CODEC_ID_MOTIONPIXELS, false}},
        {.codec = {"mvc1", "Silicon Graphics MVC1", Video, AV_CODEC_ID_MVC1, false}},
        {.codec = {"mvc2", "Silicon Graphics MVC2", Video, AV_CODEC_ID_MVC2, false}},
        {.codec = {"paf_video", "Amazing Studio PAF", Video, AV_CODEC_ID_PAF_VIDEO, false}},
        {.codec = {"pdv", "PlayDate Video", Video, AV_CODEC_ID_PDV, false}},
        {.codec = {"rl2", "RL2", Video, AV_CODEC_ID_RL2, false}},
        {.codec = {"roq", "id RoQ", Video, AV_CODEC_ID_ROQ, false}},
        {.codec = {"sanm", "LucasArts SMUSH", Video, AV_CODEC_ID_SANM, false}},
        {.codec = {"sga", "Digital Pictures SGA", Video, AV_CODEC_ID_SGA_VIDEO, false}},
        {.codec = {"sgirle", "Silicon Graphics RLE", Video, AV_CODEC_ID_SGIRLE, false}, .mp4 = "rle1"},
        {.codec = {"smacker", "Smacker", Video, AV_CODEC_ID_SMACKVIDEO, false}},
        {.codec = {"thp", "Nintendo THP", Video, AV_CODEC_ID_THP, false}},
        {.codec = {"tiertexseqvideo", "Tiertex SEQ", Video, AV_CODEC_ID_TIERTEXSEQVIDEO, false}},
        {.codec = {"tmv", "8088flex TMV", Video, AV_CODEC_ID_TMV, false}},
        {.codec = {"siff", "Beam Software VB", Video, AV_CODEC_ID_VB, false}},
        {.codec = {"vmdvideo", "Sierra VMD", Video, AV_CODEC_ID_VMDVIDEO, false}},
        {.codec = {"ws_vqa", "Westwood VQA", Video, AV_CODEC_ID_WS_VQA, false}},
        {.codec = {"xan_wc3", "Wing Commander III / Xan", Video, AV_CODEC_ID_XAN_WC3, false}},
        {.codec = {"xan_wc4", "Wing Commander IV / Xxan", Video, AV_CODEC_ID_XAN_WC4, false}, .riff = "Xxan"},
        {.codec = {"yop", "Psygnosis YOP", Video, AV_CODEC_ID_YOP, false}},

        // --- Broadcasts and the cinema -------------------------------------------------------------------
        {.codec = {"s302m", "SMPTE 302M", Audio, AV_CODEC_ID_S302M}},
        {.codec = {"dolby_e", "Dolby E", Audio, AV_CODEC_ID_DOLBY_E}},
        {.codec = {"dvaudio", "DV audio", Audio, AV_CODEC_ID_DVAUDIO},
         .mp4 = "vdva|dvca", .waveTags = {0x0215, 0x0216}},
        {.codec = {"pcm_s24daud", "PCM 24-bit (D-Cinema)", Audio, AV_CODEC_ID_PCM_S24DAUD}},
        {.codec = {"pcm_lxf", "PCM 20-bit planar (LXF)", Audio, AV_CODEC_ID_PCM_LXF}},
        {.codec = {"pcm_dvda", "PCM (DVD-Audio)", Audio, AV_CODEC_ID_PCM_DVDA}},

        // --- More lossless formats -----------------------------------------------------------------------
        {.codec = {"apac", "Marian's A-pac", Audio, AV_CODEC_ID_APAC}},
        {.codec = {"bonk", "Bonk", Audio, AV_CODEC_ID_BONK}},
        {.codec = {"osq", "OSQ (Original Sound Quality)", Audio, AV_CODEC_ID_OSQ}},
        {.codec = {"rka", "RK Audio", Audio, AV_CODEC_ID_RKA}},
        {.codec = {"wavarc", "Waveform Archiver", Audio, AV_CODEC_ID_WAVARC}},

        // --- Dictation machines, telephones and Bluetooth ------------------------------------------------
        {.codec = {"dss_sp", "DSS (dictation machines)", Audio, AV_CODEC_ID_DSS_SP}},
        {.codec = {"dss_mixed", "DSS in several qualities", Audio, AV_CODEC_ID_DSS_MIXED}},
        {.codec = {"ds2", "DS2 (dictation machines)", Audio, AV_CODEC_ID_DS2}},
        {.codec = {"evrc", "EVRC", Audio, AV_CODEC_ID_EVRC}, .mp4 = "sevc"},
        {.codec = {"g728", "G.728", Audio, AV_CODEC_ID_G728}, .waveTags = {0x0041, 0xcd02}},
        {.codec = {"misc4", "Micronas SC-4", Audio, AV_CODEC_ID_MISC4}, .waveTags = {0x0350}},
        {.codec = {"metasound", "Voxware MetaSound", Audio, AV_CODEC_ID_METASOUND}, .waveTags = {0x0075}},
        {.codec = {"siren", "Siren", Audio, AV_CODEC_ID_SIREN}},
        {.codec = {"msnsiren", "MSN Siren", Audio, AV_CODEC_ID_MSNSIREN}, .waveTags = {0x028e}},
        {.codec = {"sbc", "SBC (Bluetooth)", Audio, AV_CODEC_ID_SBC}},
        {.codec = {"aptx", "aptX (Bluetooth)", Audio, AV_CODEC_ID_APTX}},
        {.codec = {"aptx_hd", "aptX HD (Bluetooth)", Audio, AV_CODEC_ID_APTX_HD}},
        {.codec = {"dfpwm", "DFPWM", Audio, AV_CODEC_ID_DFPWM}},
        {.codec = {"mp3adu", "MP3 ADU", Audio, AV_CODEC_ID_MP3ADU}},
        {.codec = {"mp3on4", "MP3 on MPEG-4 (surround)", Audio, AV_CODEC_ID_MP3ON4}},

        // --- Older computers and players -----------------------------------------------------------------
        {.codec = {"mace3", "MACE 3:1 (Macintosh)", Audio, AV_CODEC_ID_MACE3}, .mp4 = "MAC3"},
        {.codec = {"mace6", "MACE 6:1 (Macintosh)", Audio, AV_CODEC_ID_MACE6}, .mp4 = "MAC6"},
        {.codec = {"imc", "Intel Music Coder", Audio, AV_CODEC_ID_IMC}, .waveTags = {0x0401}},
        {.codec = {"iac", "Indeo Audio", Audio, AV_CODEC_ID_IAC}, .waveTags = {0x0402}},
        {.codec = {"on2avc", "On2 AVC", Audio, AV_CODEC_ID_ON2AVC}, .waveTags = {0x0500, 0x0501}},
        {.codec = {"twinvq", "TwinVQ (VQF)", Audio, AV_CODEC_ID_TWINVQ}},
        {.codec = {"hcom", "HCOM (Macintosh)", Audio, AV_CODEC_ID_HCOM}},
        {.codec = {"8svx_exp", "8SVX exponential (Amiga)", Audio, AV_CODEC_ID_8SVX_EXP}},
        {.codec = {"8svx_fib", "8SVX Fibonacci (Amiga)", Audio, AV_CODEC_ID_8SVX_FIB}},
        {.codec = {"acelp_kelvin", "Sipro ACELP.KELVIN", Audio, AV_CODEC_ID_ACELP_KELVIN}, .waveTags = {0x0135}},
        {.codec = {"ftr", "FTR Voice", Audio, AV_CODEC_ID_FTR}, .waveTags = {0x0180, 0x4180, 0x8180}},

        // --- Games and consoles --------------------------------------------------------------------------
        {.codec = {"atrac9", "ATRAC9", Audio, AV_CODEC_ID_ATRAC9}},
        {.codec = {"binkaudio_dct", "Bink Audio (DCT)", Audio, AV_CODEC_ID_BINKAUDIO_DCT}},
        {.codec = {"binkaudio_rdft", "Bink Audio (RDFT)", Audio, AV_CODEC_ID_BINKAUDIO_RDFT}},
        {.codec = {"bmv_audio", "Discworld II BMV audio", Audio, AV_CODEC_ID_BMV_AUDIO}},
        {.codec = {"dsicinaudio", "Delphine CIN audio", Audio, AV_CODEC_ID_DSICINAUDIO}},
        {.codec = {"fastaudio", "MobiClip FastAudio", Audio, AV_CODEC_ID_FASTAUDIO}},
        {.codec = {"hca", "CRI HCA", Audio, AV_CODEC_ID_HCA}},
        {.codec = {"interplayacm", "Interplay ACM", Audio, AV_CODEC_ID_INTERPLAY_ACM}},
        {.codec = {"paf_audio", "Amazing Studio PAF audio", Audio, AV_CODEC_ID_PAF_AUDIO}},
        {.codec = {"qoa", "QOA (Quite OK Audio)", Audio, AV_CODEC_ID_QOA}},
        {.codec = {"smackaudio", "Smacker audio", Audio, AV_CODEC_ID_SMACKAUDIO}},
        {.codec = {"vmdaudio", "Sierra VMD audio", Audio, AV_CODEC_ID_VMDAUDIO}},
        {.codec = {"westwood_snd1", "Westwood Audio (SND1)", Audio, AV_CODEC_ID_WESTWOOD_SND1}},
        {.codec = {"xma1", "Xbox Media Audio", Audio, AV_CODEC_ID_XMA1}, .waveTags = {0x0165}},
        {.codec = {"xma2", "Xbox Media Audio 2", Audio, AV_CODEC_ID_XMA2}, .waveTags = {0x0166}},
        {.codec = {"cbd2_dpcm", "Cuberoot-Delta-Exact DPCM", Audio, AV_CODEC_ID_CBD2_DPCM}},
        {.codec = {"derf_dpcm", "Xilam DERF DPCM", Audio, AV_CODEC_ID_DERF_DPCM}},
        {.codec = {"gremlin_dpcm", "Gremlin DPCM", Audio, AV_CODEC_ID_GREMLIN_DPCM}},
        {.codec = {"interplay_dpcm", "Interplay DPCM", Audio, AV_CODEC_ID_INTERPLAY_DPCM}},
        {.codec = {"roq_dpcm", "id RoQ DPCM", Audio, AV_CODEC_ID_ROQ_DPCM}},
        {.codec = {"sdx2_dpcm", "Squareroot-Delta-Exact DPCM", Audio, AV_CODEC_ID_SDX2_DPCM}},
        {.codec = {"sol_dpcm", "Sol DPCM", Audio, AV_CODEC_ID_SOL_DPCM}},
        {.codec = {"wady_dpcm", "Marble WADY DPCM", Audio, AV_CODEC_ID_WADY_DPCM}},
        {.codec = {"xan_dpcm", "Xan DPCM", Audio, AV_CODEC_ID_XAN_DPCM}, .waveTags = {0x594a}},
        {.codec = {"adpcm_4xm", "4X Movie ADPCM", Audio, AV_CODEC_ID_ADPCM_4XM}},
        {.codec = {"adpcm_adx", "CRI ADX ADPCM", Audio, AV_CODEC_ID_ADPCM_ADX}},
        {.codec = {"adpcm_afc", "Nintendo Gamecube AFC ADPCM", Audio, AV_CODEC_ID_ADPCM_AFC}},
        {.codec = {"adpcm_agm", "AmuseGraphics Movie AGM ADPCM", Audio, AV_CODEC_ID_ADPCM_AGM}},
        {.codec = {"adpcm_aica", "Yamaha AICA ADPCM", Audio, AV_CODEC_ID_ADPCM_AICA}},
        {.codec = {"adpcm_argo", "Argonaut Games ADPCM", Audio, AV_CODEC_ID_ADPCM_ARGO}},
        {.codec = {"adpcm_ct", "Creative Technology ADPCM", Audio, AV_CODEC_ID_ADPCM_CT}, .waveTags = {0x0200}},
        {.codec = {"adpcm_dtk", "Nintendo Gamecube DTK ADPCM", Audio, AV_CODEC_ID_ADPCM_DTK}},
        {.codec = {"adpcm_ea", "Electronic Arts ADPCM", Audio, AV_CODEC_ID_ADPCM_EA}},
        {.codec = {"adpcm_ea_maxis_xa", "Electronic Arts Maxis CDROM XA ADPCM", Audio, AV_CODEC_ID_ADPCM_EA_MAXIS_XA}},
        {.codec = {"adpcm_ea_r1", "Electronic Arts R1 ADPCM", Audio, AV_CODEC_ID_ADPCM_EA_R1}},
        {.codec = {"adpcm_ea_r2", "Electronic Arts R2 ADPCM", Audio, AV_CODEC_ID_ADPCM_EA_R2}},
        {.codec = {"adpcm_ea_r3", "Electronic Arts R3 ADPCM", Audio, AV_CODEC_ID_ADPCM_EA_R3}},
        {.codec = {"adpcm_ea_xas", "Electronic Arts XAS ADPCM", Audio, AV_CODEC_ID_ADPCM_EA_XAS}},
        {.codec = {"adpcm_g726le", "G.726 little-endian", Audio, AV_CODEC_ID_ADPCM_G726LE}},
        {.codec = {"adpcm_ima_acorn", "Acorn Replay IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_ACORN}},
        {.codec = {"adpcm_ima_alp", "High Voltage Software ALP IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_ALP}},
        {.codec = {"adpcm_ima_apc", "CRYO APC IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_APC}},
        {.codec = {"adpcm_ima_apm", "Ubisoft APM IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_APM}},
        {.codec = {"adpcm_ima_citrix", "Citrix IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_CITRIX}, .waveTags = {0x0400}},
        {.codec = {"adpcm_ima_cunning", "Cunning Developments IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_CUNNING}},
        {.codec = {"adpcm_ima_dat4", "Eurocom DAT4 IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_DAT4}},
        {.codec = {"adpcm_ima_dk3", "Duck DK3 IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_DK3}, .waveTags = {0x0062}},
        {.codec = {"adpcm_ima_dk4", "Duck DK4 IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_DK4}, .waveTags = {0x0061}},
        {.codec = {"adpcm_ima_ea_eacs", "Electronic Arts EACS IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_EA_EACS}},
        {.codec = {"adpcm_ima_ea_sead", "Electronic Arts SEAD IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_EA_SEAD}},
        {.codec = {"adpcm_ima_iss", "Funcom ISS IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_ISS}},
        {.codec = {"adpcm_ima_moflex", "MobiClip MOFLEX IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_MOFLEX}},
        {.codec = {"adpcm_ima_mtf", "Capcom's MT Framework IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_MTF}},
        {.codec = {"adpcm_ima_oki", "Dialogic OKI IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_OKI},
         .waveTags = {0x0010, 0x0017}},
        {.codec = {"adpcm_ima_rad", "Radical IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_RAD}},
        {.codec = {"adpcm_ima_ssi", "Simon & Schuster Interactive IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_SSI}},
        {.codec = {"adpcm_ima_smjpeg", "Loki SDL MJPEG IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_SMJPEG}},
        {.codec = {"adpcm_ima_ws", "Westwood IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_WS}},
        {.codec = {"adpcm_ima_xbox", "Xbox IMA ADPCM", Audio, AV_CODEC_ID_ADPCM_IMA_XBOX}, .waveTags = {0x0069}},
        {.codec = {"adpcm_mtaf", "MTAF ADPCM", Audio, AV_CODEC_ID_ADPCM_MTAF}},
        {.codec = {"adpcm_psx", "Playstation ADPCM", Audio, AV_CODEC_ID_ADPCM_PSX}},
        {.codec = {"adpcm_rhetorex", "Rhetorex ADPCM", Audio, AV_CODEC_ID_ADPCM_RHETOREX}, .waveTags = {0x0100}},
        {.codec = {"adpcm_sanyo", "Sanyo ADPCM", Audio, AV_CODEC_ID_ADPCM_SANYO}, .waveTags = {0x0125}},
        {.codec = {"adpcm_sbpro_2", "Sound Blaster Pro 2-bit ADPCM", Audio, AV_CODEC_ID_ADPCM_SBPRO_2}},
        {.codec = {"adpcm_sbpro_3", "Sound Blaster Pro 2.6-bit ADPCM", Audio, AV_CODEC_ID_ADPCM_SBPRO_3}},
        {.codec = {"adpcm_sbpro_4", "Sound Blaster Pro 4-bit ADPCM", Audio, AV_CODEC_ID_ADPCM_SBPRO_4}},
        {.codec = {"adpcm_thp", "Nintendo THP ADPCM", Audio, AV_CODEC_ID_ADPCM_THP}},
        {.codec = {"adpcm_thp_le", "Nintendo THP (Little-Endian) ADPCM", Audio, AV_CODEC_ID_ADPCM_THP_LE}},
        {.codec = {"adpcm_vima", "LucasArts VIMA", Audio, AV_CODEC_ID_ADPCM_VIMA}},
        {.codec = {"adpcm_xa", "CDROM XA ADPCM", Audio, AV_CODEC_ID_ADPCM_XA}},
        {.codec = {"adpcm_xmd", "Konami XMD ADPCM", Audio, AV_CODEC_ID_ADPCM_XMD}},
        {.codec = {"adpcm_zork", "Zork ADPCM", Audio, AV_CODEC_ID_ADPCM_ZORK}},

        // --- The rest of PCM -----------------------------------------------------------------------------
        {.codec = {"pcm_f16le", "PCM 16.8 floating point", Audio, AV_CODEC_ID_PCM_F16LE}},
        {.codec = {"pcm_f24le", "PCM 24.0 floating point", Audio, AV_CODEC_ID_PCM_F24LE}},
        {.codec = {"pcm_s8_planar", "PCM 8-bit signed planar", Audio, AV_CODEC_ID_PCM_S8_PLANAR}},
        {.codec = {"pcm_s64le", "PCM 64-bit", Audio, AV_CODEC_ID_PCM_S64LE}},
        {.codec = {"pcm_s64be", "PCM 64-bit big-endian", Audio, AV_CODEC_ID_PCM_S64BE}},
        {.codec = {"pcm_sga", "PCM (Digital Pictures SGA)", Audio, AV_CODEC_ID_PCM_SGA}},
        {.codec = {"pcm_u16le", "PCM 16-bit unsigned", Audio, AV_CODEC_ID_PCM_U16LE}},
        {.codec = {"pcm_u16be", "PCM 16-bit unsigned big-endian", Audio, AV_CODEC_ID_PCM_U16BE}},
        {.codec = {"pcm_u24le", "PCM 24-bit unsigned", Audio, AV_CODEC_ID_PCM_U24LE}},
        {.codec = {"pcm_u24be", "PCM 24-bit unsigned big-endian", Audio, AV_CODEC_ID_PCM_U24BE}},
        {.codec = {"pcm_u32le", "PCM 32-bit unsigned", Audio, AV_CODEC_ID_PCM_U32LE}},
        {.codec = {"pcm_u32be", "PCM 32-bit unsigned big-endian", Audio, AV_CODEC_ID_PCM_U32BE}},
        {.codec = {"pcm_vidc", "PCM (Archimedes VIDC)", Audio, AV_CODEC_ID_PCM_VIDC}},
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
        codecs.reserve(Rows().size() + RareRows().size()); // the subtypes point into this vector
        Add(Rows(), false);
        Add(RareRows(), true);
    }

private:
    void Add(const std::vector<Row>& rows, bool areRare)
    {
        for (const Row& row : rows)
        {
            Codec* codec = &codecs.emplace_back(row.codec);
            codec->isRare = areRare;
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
            if (row.codec.avCodecId == AV_CODEC_ID_AC4)
            {
                add(kAc4V1Stream, Framing::Stream);
                add(kAc4V2Stream, Framing::Stream);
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
