#include "pch.h"

#include "image/open_picture.h"
#include "image/codec_picture_reader.h"
#include "image/dicom_reader.h"
#include "image/heif_reader.h"
#include "image/jxl_reader.h"
#include "image/painting_reader.h"
#include "image/psd_reader.h"
#include "image/raw_photo_reader.h"
#include "image/svg_reader.h"
#include "image/xcf_reader.h"

namespace lc
{

const PictureFormat* FindPictureFormat(std::span<const PictureFormat> formats, InputStream& input)
{
    std::array<uint8_t, 2064> beginning{}; // Photo CDs say what they are after 2048 bytes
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
    if (found == formats.end())
    {
        return nullptr;
    }
    const std::span<const uint8_t> data(beginning.data(), static_cast<size_t>(std::max(read, 0)));
    const bool isDrawing = data[0] != 0x1f || IsCompressedText(data);
    return found->codec != AV_CODEC_ID_SVG || isDrawing ? &*found : nullptr;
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

std::unique_ptr<PictureReader> OpenPicture(const PictureFormat& format, std::unique_ptr<InputStream> input)
{
    switch (format.kind)
    {
    case PictureKind::Heif:
        return std::make_unique<HeifReader>(std::move(input));
    case PictureKind::RawPhoto:
        return std::make_unique<RawPhotoReader>(std::move(input));
    case PictureKind::Dicom:
        return std::make_unique<DicomReader>(std::move(input));
    case PictureKind::Xcf:
        return std::make_unique<XcfReader>(std::move(input));
    case PictureKind::Painting:
        return std::make_unique<PaintingReader>(std::move(input));
    case PictureKind::Codec:
        break;
    }
    switch (format.codec)
    {
    case AV_CODEC_ID_JPEGXL:
        return std::make_unique<JxlReader>(std::move(input));
    case AV_CODEC_ID_PSD:
        return std::make_unique<PsdReader>(std::move(input));
    case AV_CODEC_ID_SVG:
        return std::make_unique<SvgReader>(std::move(input));
    default:
        return std::make_unique<CodecPictureReader>(std::move(input), format.codec);
    }
}

} // namespace lc
