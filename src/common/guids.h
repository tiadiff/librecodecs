#pragma once

// Every identifier LibreCodecs registers with Windows. They are part of the interface: never reuse one
// for something else.

#include <guiddef.h>

namespace lc
{

// clang-format off

// {29D35099-5A65-49F6-9738-E77AF7BE962F}
inline constexpr GUID CLSID_VideoDecoder = {0x29d35099, 0x5a65, 0x49f6, 0x97, 0x38, 0xe7, 0x7a, 0xf7, 0xbe, 0x96, 0x2f};

// {750FE6E8-4890-4938-A174-C70D6592B669}
inline constexpr GUID CLSID_AudioDecoder = {0x750fe6e8, 0x4890, 0x4938, 0xa1, 0x74, 0xc7, 0x0d, 0x65, 0x92, 0xb6, 0x69};

// {5327220B-9EAD-47D9-B6F0-39DB17A4DBE1}
inline constexpr GUID CLSID_ByteStreamHandler = {0x5327220b, 0x9ead, 0x47d9, 0xb6, 0xf0, 0x39, 0xdb, 0x17, 0xa4, 0xdb, 0xe1};

// {C1E0161C-8C69-4457-9E08-E3B5732333FE}
inline constexpr GUID CLSID_RescueHandler = {0xc1e0161c, 0x8c69, 0x4457, 0x9e, 0x08, 0xe3, 0xb5, 0x73, 0x23, 0x33, 0xfe};

// {A8FA16FE-6F4D-42D6-A8B7-5187007A5065}
inline constexpr GUID CLSID_ImageDecoder = {0xa8fa16fe, 0x6f4d, 0x42d6, 0xa8, 0xb7, 0x51, 0x87, 0x00, 0x7a, 0x50, 0x65};

// {518FB1A3-770D-403A-9A2D-7530330C73C7}
inline constexpr GUID CLSID_JpegXlDecoder = {0x518fb1a3, 0x770d, 0x403a, 0x9a, 0x2d, 0x75, 0x30, 0x33, 0x0c, 0x73, 0xc7};

// All other pictures that Windows does not know.
// {4B001C78-B0FF-4B00-B5B3-4E3BF564E48D}
inline constexpr GUID CLSID_PictureDecoder = {0x4b001c78, 0xb0ff, 0x4b00, 0xb5, 0xb3, 0x4e, 0x3b, 0xf5, 0x64, 0xe4, 0x8d};

// {0878399D-E9CF-4EEE-8962-E02AC240A2EE}
inline constexpr GUID CLSID_RawPhotoDecoder = {0x0878399d, 0xe9cf, 0x4eee, 0x89, 0x62, 0xe0, 0x2a, 0xc2, 0x40, 0xa2, 0xee};

// {BC2ADA92-E683-4E61-A4C1-84D25B4B6587}
inline constexpr GUID CLSID_ThumbnailProvider = {0xbc2ada92, 0xe683, 0x4e61, 0xa4, 0xc1, 0x84, 0xd2, 0x5b, 0x4b, 0x65, 0x87};

// {FA5E3311-6A34-45C9-8744-598FE4EB9715}
inline constexpr GUID CLSID_PropertyHandler = {0xfa5e3311, 0x6a34, 0x45c9, 0x87, 0x44, 0x59, 0x8f, 0xe4, 0xeb, 0x97, 0x15};

// The part of it that reads the files, in a process of its own. This is also the identifier of that process.
// {8865A1CD-102F-44DF-BB87-EB1FCB1BD362}
inline constexpr GUID CLSID_PropertyReader = {0x8865a1cd, 0x102f, 0x44df, 0xbb, 0x87, 0xeb, 0x1f, 0xcb, 0x1b, 0xd3, 0x62};

// What the Task Scheduler starts for everybody who logs on.
// {5108C288-9CE2-443C-A2A3-A792325D36C1}
inline constexpr GUID CLSID_UserSetup = {0x5108c288, 0x9ce2, 0x443c, 0xa2, 0xa3, 0xa7, 0x92, 0x32, 0x5d, 0x36, 0xc1};

// The kinds of pictures. Those for JPEG XL and raw photos come from Microsoft, but older versions of the SDK do not
// have them.
// {FEC14E3F-427A-4736-AAE6-27ED84F69322}
inline constexpr GUID CONTAINER_JpegXl = {0xfec14e3f, 0x427a, 0x4736, 0xaa, 0xe6, 0x27, 0xed, 0x84, 0xf6, 0x93, 0x22};
// {FE99CE60-F19C-433C-A3AE-00ACEFA9CA21}
inline constexpr GUID CONTAINER_RawPhoto = {0xfe99ce60, 0xf19c, 0x433c, 0xa3, 0xae, 0x00, 0xac, 0xef, 0xa9, 0xca, 0x21};
// {9E01593A-2D81-434E-988C-3D1410C48749}
inline constexpr GUID CONTAINER_Picture = {0x9e01593a, 0x2d81, 0x434e, 0x98, 0x8c, 0x3d, 0x14, 0x10, 0xc4, 0x87, 0x49};

// The vendor of the image decoders.
// {EC7A9F4E-1A2D-41AD-871D-4CD97F73CA22}
inline constexpr GUID VENDOR_LibreCodecs = {0xec7a9f4e, 0x1a2d, 0x41ad, 0x87, 0x1d, 0x4c, 0xd9, 0x7f, 0x73, 0xca, 0x22};

// Subtypes for codecs that have no official one: the AVCodecID is added to Data1. Only the media source of
// LibreCodecs produces them and only its decoders accept them. Data1 must not be the AVCodecID alone: Windows often
// looks at this part only, and would take Sorenson Spark (21) for uncompressed pictures (D3DFMT_A8R8G8B8).
// {5B87B5AC-DAB8-43ED-8DD2-836752AA3E65}
inline constexpr GUID PrivateVideoFormat_Base = {0x5b87b5ac, 0xdab8, 0x43ed, 0x8d, 0xd2, 0x83, 0x67, 0x52, 0xaa, 0x3e, 0x65};
// {B4051E43-278E-45D8-83C3-A74E2FE54395}
inline constexpr GUID PrivateAudioFormat_Base = {0xb4051e43, 0x278e, 0x45d8, 0x83, 0xc3, 0xa7, 0x4e, 0x2f, 0xe5, 0x43, 0x95};

// UINT32 media type attribute: AVCodecParameters::bits_per_coded_sample.
// {46FB8017-4CA0-4A57-941D-1BB97C512252}
inline constexpr GUID MT_BITS_PER_CODED_SAMPLE = {0x46fb8017, 0x4ca0, 0x4a57, 0x94, 0x1d, 0x1b, 0xb9, 0x7c, 0x51, 0x22, 0x52};

// Blob media type attribute: the name FFmpeg has for the format of the pictures, such as "yuv420p10le".
// {ACCECF3D-7B81-422B-951A-82026E607D8D}
inline constexpr GUID MT_PIXEL_FORMAT = {0xaccecf3d, 0x7b81, 0x422b, 0x95, 0x1a, 0x82, 0x02, 0x6e, 0x60, 0x7d, 0x8d};

// UINT32 media type attribute: AVCodecParameters::video_delay, how many pictures have to wait for others to be sorted.
// {27B0E4C5-59E3-4EF0-9F9D-4B8C22A9D0E6}
inline constexpr GUID MT_VIDEO_DELAY = {0x27b0e4c5, 0x59e3, 0x4ef0, 0x9f, 0x9d, 0x4b, 0x8c, 0x22, 0xa9, 0xd0, 0xe6};

// UINT32 media type attribute: whether the times of the samples only say in which order they are decoded.
// {A6FCC863-BF16-4A74-88D9-4B028B57CFA6}
inline constexpr GUID MT_HAS_DECODING_TIMES = {0xa6fcc863, 0xbf16, 0x4a74, 0x88, 0xd9, 0x4b, 0x02, 0x8b, 0x57, 0xcf, 0xa6};

// Blob sample attribute: what FFmpeg says about a packet besides its data. Every part of it begins with a number of
// AVPacketSideDataType and its size, both with 32 bits.
// {89ABC196-A78D-4284-9ADD-9B402A7F89D8}
inline constexpr GUID SAMPLE_SIDE_DATA = {0x89abc196, 0xa78d, 0x4284, 0x9a, 0xdd, 0x9b, 0x40, 0x2a, 0x7f, 0x89, 0xd8};

// UINT32 sample attribute: whether the frame is only there so that others can be decoded, and nobody shall see it.
// {EA8AE608-BDD5-4FE8-8C96-59F008B0FA86}
inline constexpr GUID SAMPLE_IS_HIDDEN = {0xea8ae608, 0xbdd5, 0x4fe8, 0x8c, 0x96, 0x59, 0xf0, 0x08, 0xb0, 0xfa, 0x86};

// clang-format on

} // namespace lc
