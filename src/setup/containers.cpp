#include "pch.h"

#include "setup/containers.h"

namespace lc
{
namespace
{

constexpr Container kContainers[] = {
    // Video
    {L".flv", L"video/x-flv", L"Flash video", true},
    {L".f4v", L"video/x-f4v", L"Flash video", true},
    {L".ogv", L"video/ogg", L"Ogg video", true},
    {L".ogm", L"video/x-ogm", L"Ogg video", true},
    {L".mxf", L"application/mxf", L"Material Exchange Format", true},
    {L".gxf", L"application/gxf", L"General Exchange Format", true},
    {L".rm", L"application/vnd.rn-realmedia", L"RealMedia", true},
    {L".rmvb", L"application/vnd.rn-realmedia-vbr", L"RealMedia", true},
    {L".rv", L"video/vnd.rn-realvideo", L"RealVideo", true},
    {L".nut", L"video/x-nut", L"NUT", true},
    {L".nsv", L"video/x-nsv", L"Nullsoft Streaming Video", true},
    {L".amv", L"video/x-amv", L"AMV", true},
    {L".divx", L"video/divx", L"DivX", true},
    {L".dv", L"video/x-dv", L"DV", true},
    {L".dif", L"video/x-dv", L"DV", true},
    {L".y4m", L"video/x-yuv4mpeg", L"YUV4MPEG", true},
    {L".ivf", L"video/x-ivf", L"IVF", true},
    // Video without a container
    {L".hevc", L"video/hevc", L"HEVC stream", true},
    {L".h265", L"video/h265", L"HEVC stream", true},
    {L".265", L"video/h265", L"HEVC stream", true},
    {L".h264", L"video/h264", L"H.264 stream", true},
    {L".264", L"video/h264", L"H.264 stream", true},
    {L".avc", L"video/avc", L"H.264 stream", true},
    {L".vvc", L"video/vvc", L"VVC stream", true},
    {L".h266", L"video/h266", L"VVC stream", true},
    {L".266", L"video/h266", L"VVC stream", true},
    {L".obu", L"video/av1", L"AV1 stream", true},
    {L".av1", L"video/av1", L"AV1 stream", true},
    {L".m2v", L"video/mpeg2", L"MPEG-2 stream", true},
    {L".m1v", L"video/mpeg", L"MPEG-1 stream", true},
    {L".mpv", L"video/mpeg", L"MPEG stream", true},
    {L".m4e", L"video/mp4v-es", L"MPEG-4 stream", true},
    {L".avs", L"video/x-avs", L"AVS stream", true},
    // Windows opens some of these, but by far not all; it comes first and we help out.
    {L".mpg", L"video/mpeg", L"MPEG video", true},
    {L".mpeg", L"video/mpeg", L"MPEG video", true},
    {L".mpe", L"video/mpeg", L"MPEG video", true},
    {L".m2p", L"video/mpeg", L"MPEG video", true},
    {L".vob", L"video/dvd", L"DVD video", true},
    {L".vro", L"video/dvd", L"DVD video", true},
    {L".evo", L"video/dvd", L"HD DVD video", true},
    {L".trp", L"video/mp2t", L"Broadcast recording", true},
    {L".tp", L"video/mp2t", L"Broadcast recording", true},
    {L".mkv", L"video/x-matroska", L"Matroska video", true},
    // Audio
    {L".ogg", L"audio/ogg", L"Ogg audio", false},
    {L".oga", L"audio/ogg", L"Ogg audio", false},
    {L".opus", L"audio/opus", L"Opus audio", false},
    {L".spx", L"audio/speex", L"Speex audio", false},
    {L".ape", L"audio/x-ape", L"Monkey's Audio", false},
    {L".wv", L"audio/x-wavpack", L"WavPack", false},
    {L".tta", L"audio/x-tta", L"True Audio", false},
    {L".tak", L"audio/x-tak", L"TAK", false},
    {L".mpc", L"audio/x-musepack", L"Musepack", false},
    {L".mp+", L"audio/x-musepack", L"Musepack", false},
    {L".mpp", L"audio/x-musepack", L"Musepack", false},
    {L".shn", L"audio/x-shorten", L"Shorten", false},
    {L".dts", L"audio/vnd.dts", L"DTS", false},
    {L".dtshd", L"audio/vnd.dts.hd", L"DTS-HD", false},
    {L".thd", L"audio/vnd.dolby.mlp", L"Dolby TrueHD", false},
    {L".mlp", L"audio/vnd.dolby.mlp", L"Meridian Lossless Packing", false},
    {L".dsf", L"audio/x-dsf", L"DSD audio", false},
    {L".dff", L"audio/x-dff", L"DSD audio", false},
    {L".ra", L"audio/vnd.rn-realaudio", L"RealAudio", false},
    {L".oma", L"audio/x-oma", L"Sony OpenMG", false},
    {L".aa3", L"audio/x-oma", L"Sony OpenMG", false},
    {L".caf", L"audio/x-caf", L"Core Audio Format", false},
    {L".aif", L"audio/aiff", L"AIFF", false},
    {L".aiff", L"audio/aiff", L"AIFF", false},
    {L".aifc", L"audio/aiff", L"AIFF", false},
    {L".au", L"audio/basic", L"Sun audio", false},
    {L".snd", L"audio/basic", L"Sun audio", false},
    {L".voc", L"audio/x-voc", L"Creative Voice", false},
    {L".w64", L"audio/x-w64", L"Sony Wave64", false},
    {L".gsm", L"audio/x-gsm", L"GSM", false},
    {L".qcp", L"audio/qcelp", L"PureVoice", false},
    {L".mka", L"audio/x-matroska", L"Matroska audio", false},
};

// Windows looks at the MIME type first. The extension is for computers where the types have none.
constexpr const wchar_t* kRescuedTypes[] = {
    // clang-format off
    L".mp4", L"video/mp4", L".m4v", L"video/x-m4v", L".m4a", L"audio/mp4", L"audio/x-m4a",
    L".mov", L"video/quicktime",
    L".mkv", L"video/x-matroska", L".mk3d", L".mka", L"audio/x-matroska",
    L".webm", L"video/webm",
    L".ts", L".m2ts", L".mts", L".m2t", L".tod", L"video/vnd.dlna.mpeg-tts",
    L".mpg", L".mpeg", L".vob", L".mod", L"video/mpeg",
    L".aac", L".adts", L"audio/aac", L"audio/vnd.dlna.adts",
    L".flac", L"audio/x-flac",
    L".avi", L"video/avi", // the other names of this type stay with Windows, so that its source stays approved
    // clang-format on
};

} // namespace

std::span<const Container> Containers() noexcept
{
    return kContainers;
}

std::span<const wchar_t* const> RescuedTypes() noexcept
{
    return kRescuedTypes;
}

} // namespace lc
