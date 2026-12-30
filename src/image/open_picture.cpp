#include "pch.h"

#include "image/open_picture.h"
#include "image/codec_picture_reader.h"
#include "image/dds_reader.h"
#include "image/dicom_reader.h"
#include "image/embedded_picture_reader.h"
#include "image/heif_reader.h"
#include "image/illustrator_reader.h"
#include "image/jxl_reader.h"
#include "image/previews.h"
#include "image/psd_reader.h"
#include "image/raw_photo_reader.h"
#include "image/svg_reader.h"
#include "image/xcf_reader.h"

#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{

// Drawings are written in the same language as many other files, such as books. What the first element is called says
// what it is.
static bool IsOtherText(std::string_view text) noexcept
{
    for (size_t place = text.find('<'); place != text.npos; place = text.find('<', place + 1))
    {
        const std::string_view rest = text.substr(place + 1);
        if (rest.starts_with("!--"))
        {
            place = text.find("-->", place);
        }
        else if (!rest.starts_with('?') && !rest.starts_with('!'))
        {
            const size_t end = rest.find_first_of(" \t\r\n/>");
            const std::string_view name = rest.substr(0, end);
            return end != rest.npos && name.substr(name.find(':') + 1) != "svg";
        }
        if (place == text.npos)
        {
            break;
        }
    }
    return false; // There are only remarks until now.
}

const PictureFormat* FindPictureFormat(std::span<const PictureFormat> formats, InputStream& input)
{
    std::array<uint8_t, 2064> beginning{}; // Photo CDs say what they are after 2048 bytes
    avio_seek(input.Context(), 0, SEEK_SET);
    const int read = avio_read(input.Context(), beginning.data(), static_cast<int>(beginning.size()));
    avio_seek(input.Context(), 0, SEEK_SET);
    const std::span<const uint8_t> data(beginning.data(), static_cast<size_t>(std::max(read, 0)));
    const auto matches = [&](const FilePattern& pattern) { return Matches(pattern, data); };
    const auto found = std::ranges::find_if(
        formats, [&](const PictureFormat& format) { return std::ranges::any_of(format.patterns, matches); });
    if (found == formats.end())
    {
        return nullptr;
    }
    const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    const bool isDrawing = data[0] == 0x1f ? IsCompressedText(data) : !IsOtherText(text);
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

std::unique_ptr<PictureReader> OpenPicture(const PictureFormat& format, std::unique_ptr<InputStream> input, int maxSize)
{
    switch (format.kind)
    {
    case PictureKind::Heif:
        return std::make_unique<HeifReader>(std::move(input));
    case PictureKind::RawPhoto:
        return std::make_unique<RawPhotoReader>(std::move(input), maxSize);
    case PictureKind::Dicom:
        return std::make_unique<DicomReader>(std::move(input));
    case PictureKind::Xcf:
        return std::make_unique<XcfReader>(std::move(input));
    case PictureKind::Painting:
        return OpenPainting(*input);
    case PictureKind::Dds:
        return std::make_unique<DdsReader>(std::move(input));
    case PictureKind::Illustrator:
        return std::make_unique<IllustratorReader>(std::move(input), maxSize > 0);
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

std::unique_ptr<PictureReader> OpenPicture(std::span<const uint8_t> file)
{
    if (EmbeddedPictureReader::Knows(file))
    {
        return std::make_unique<EmbeddedPictureReader>(file);
    }
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, file.empty());
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(file.data(), static_cast<UINT>(file.size())));
    THROW_IF_NULL_ALLOC(stream);
    auto input = InputStream::Create(stream.get());
    const PictureFormat* const format = FindPictureFormat(*input);
    THROW_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !format || format->kind != PictureKind::Codec);
    return OpenPicture(*format, std::move(input));
}

} // namespace lc
