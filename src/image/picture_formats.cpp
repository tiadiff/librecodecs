#include "pch.h"

#include "image/picture_formats.h"
#include "common/guids.h"
#include "image/codec_picture_reader.h"
#include "image/heif_reader.h"
#include "image/jxl_reader.h"
#include "image/psd_reader.h"

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_literals;

template <typename Reader>
std::unique_ptr<PictureReader> Open(std::unique_ptr<InputStream> input)
{
    return std::make_unique<Reader>(std::move(input));
}

template <AVCodecID Codec>
std::unique_ptr<PictureReader> OpenCodec(std::unique_ptr<InputStream> input)
{
    return std::make_unique<CodecPictureReader>(std::move(input), Codec);
}

FilePattern Exactly(std::string bytes, uint32_t position = 0)
{
    const size_t size = bytes.size();
    return {position, std::move(bytes), std::string(size, '\xff')};
}

// These files say what they are with four characters after "ftyp".
std::vector<FilePattern> HeifPatterns(std::initializer_list<const char*> brands)
{
    std::vector<FilePattern> patterns;
    for (const std::string brand : brands)
    {
        patterns.push_back(Exactly("ftyp" + brand, 4));
    }
    return patterns;
}

// Targa files do not begin with anything special. They are recognised by what makes sense: a palette is described if
// there is one and not otherwise, and pixels have 8, 15, 16, 24 or 32 bits.
std::vector<FilePattern> TargaPatterns()
{
    const std::string anySize(8, '\0');
    const auto pattern = [&](std::string beginning, std::string beginningMask, std::string depth,
                             std::string depthMask) {
        return FilePattern{1, std::move(beginning) + anySize + std::move(depth) + "\0"s,
                           std::move(beginningMask) + anySize + std::move(depthMask) + "\xc0"};
    };
    return {
        pattern("\x00\x02\x00\x00\x00\x00\x00"s, "\xff\xf6\xff\xff\xff\xff\xff"s, "\x00"s, "\xc7"),
        pattern("\x00\x02\x00\x00\x00\x00\x00"s, "\xff\xf6\xff\xff\xff\xff\xff"s, "\x0f"s, "\xff"),
        pattern("\x01\x01\x00\x00\x00\x00\x00"s, "\xff\xf7\x00\xff\x00\xfe\x00"s, "\x08"s, "\xff"),
    };
}

// The letter P, a digit or letter for the kind, and white space.
std::vector<FilePattern> PortableMapPatterns()
{
    std::vector<FilePattern> patterns;
    for (const auto& [kind, kindMask] : {std::pair{'0', '\xf8'}, std::pair{'F', '\xdf'}, std::pair{'H', '\xdf'}})
    {
        for (const auto& [space, spaceMask] : {std::pair{'\x08', '\xf8'}, std::pair{' ', '\xff'}})
        {
            patterns.push_back({0, {'P', kind, space}, {'\xff', kindMask, spaceMask}});
        }
    }
    return patterns;
}

} // namespace

const std::vector<ImagingClass>& ImagingClasses()
{
    static const std::vector<ImagingClass> classes = {
        {
            .clsid = CLSID_ImageDecoder,
            .container = GUID_ContainerFormatHeif,
            .name = L"LibreCodecs HEIC and AVIF Decoder",
            .formats =
                {
                    // There are two names for every way to code the picture, for photos and for films, and more
                    // for HEVC.
                    {{L".heic", L".heif", L".hif"},
                     {L"image/heic", L"image/heif"},
                     HeifPatterns({"mif1", "mif2", "msf1", "heic", "heix", "heim", "heis", "hevc", "hevx", "hevm",
                                   "hevs", "avci", "avcs", "vvic", "vvis", "jpeg", "jpgs", "j2ki", "j2is"}),
                     Open<HeifReader>},
                    {{L".avif"}, {L"image/avif"}, HeifPatterns({"avif", "avis"}), Open<HeifReader>},
                },
        },
        {
            .clsid = CLSID_JpegXlDecoder,
            .container = CONTAINER_JpegXl,
            .name = L"LibreCodecs JPEG XL Decoder",
            .formats =
                {
                    {{L".jxl"},
                     {L"image/jxl"},
                     {Exactly("\xff\x0a"), Exactly("\0\0\0\x0cJXL \r\n\x87\n"s)},
                     Open<JxlReader>},
                },
        },
        {
            .clsid = CLSID_PictureDecoder,
            .container = CONTAINER_Picture,
            .name = L"LibreCodecs Picture Decoder",
            .formats =
                {
                    {{L".psd", L".psb"},
                     {L"image/vnd.adobe.photoshop"},
                     {{0, "8BPS\0\0"s, "\xff\xff\xff\xff\xff\xfc"}},
                     Open<PsdReader>},
                    {{L".jp2", L".j2k", L".j2c", L".jpc", L".jpx", L".jpf"},
                     {L"image/jp2"},
                     {Exactly("\0\0\0\x0cjP  \r\n\x87\n"s), Exactly("\xff\x4f\xff\x51")},
                     OpenCodec<AV_CODEC_ID_JPEG2000>},
                    {{L".exr"}, {L"image/x-exr"}, {Exactly("\x76\x2f\x31\x01")}, OpenCodec<AV_CODEC_ID_EXR>},
                    {{L".hdr"},
                     {L"image/vnd.radiance"},
                     {Exactly("#?RADIANCE\n"), Exactly("#?RGBE\n")},
                     OpenCodec<AV_CODEC_ID_RADIANCE_HDR>},
                    {{L".qoi"}, {L"image/qoi"}, {Exactly("qoif")}, OpenCodec<AV_CODEC_ID_QOI>},
                    {{L".pcx"},
                     {L"image/vnd.zbrush.pcx"},
                     {{0, "\x0a\x00\x01\x00"s, "\xff\xf8\xff\xf0"}},
                     OpenCodec<AV_CODEC_ID_PCX>},
                    // The ones for light are not listed: .pfm files usually are fonts.
                    {{L".ppm", L".pgm", L".pbm", L".pnm", L".pam"},
                     {L"image/x-portable-anymap"},
                     PortableMapPatterns(),
                     OpenCodec<AV_CODEC_ID_PPM>},
                    {{L".dpx"}, {L"image/dpx"}, {Exactly("SDPX"), Exactly("XPDS")}, OpenCodec<AV_CODEC_ID_DPX>},
                    {{L".sgi", L".rgb", L".rgba", L".bw"},
                     {L"image/sgi"},
                     {{0, "\x01\xda\x00\x00\x00\x00"s, "\xff\xff\xfe\xfc\xff\xfc"}},
                     OpenCodec<AV_CODEC_ID_SGI>},
                    {{L".ras", L".sun"},
                     {L"image/x-sun-raster"},
                     {Exactly("\x59\xa6\x6a\x95")},
                     OpenCodec<AV_CODEC_ID_SUNRAST>},
                    {{L".tga"}, {L"image/x-tga"}, TargaPatterns(), OpenCodec<AV_CODEC_ID_TARGA>},
                },
        },
    };
    return classes;
}

const PictureFormat* FindPictureFormat(std::span<const PictureFormat> formats, InputStream& input)
{
    std::array<uint8_t, 32> beginning{};
    avio_seek(input.Context(), 0, SEEK_SET);
    const int read = avio_read(input.Context(), beginning.data(), static_cast<int>(beginning.size()));
    avio_seek(input.Context(), 0, SEEK_SET);
    const auto matches = [&](const FilePattern& pattern) {
        if (read < static_cast<int>(pattern.position + pattern.bytes.size()))
        {
            return false;
        }
        for (size_t i = 0; i < pattern.bytes.size(); ++i)
        {
            const int difference = beginning[pattern.position + i] ^ static_cast<uint8_t>(pattern.bytes[i]);
            if ((difference & static_cast<uint8_t>(pattern.mask[i])) != 0)
            {
                return false;
            }
        }
        return true;
    };
    const auto found = std::ranges::find_if(
        formats, [&](const PictureFormat& format) { return std::ranges::any_of(format.patterns, matches); });
    return found != formats.end() ? &*found : nullptr;
}

const PictureFormat* FindPictureFormat(InputStream& input)
{
    for (const ImagingClass& type : ImagingClasses())
    {
        if (const PictureFormat* format = FindPictureFormat(type.formats, input))
        {
            return format;
        }
    }
    return nullptr;
}

} // namespace lc
