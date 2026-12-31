#include "pch.h"

#include "image/open_picture.h"
#include "common/unpack.h"
#include "common/xml.h"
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
#include "office/metafile.h"

#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{

const PictureFormat* FindPictureFormat(std::span<const PictureFormat> formats, InputStream& input)
{
    std::array<uint8_t, 2064> beginning{}; // Photo CDs say what they are after 2048 bytes
    avio_seek(input.Context(), 0, SEEK_SET);
    const int read = avio_read(input.Context(), beginning.data(), static_cast<int>(beginning.size()));
    avio_seek(input.Context(), 0, SEEK_SET);
    std::span<const uint8_t> data(beginning.data(), static_cast<size_t>(std::max(read, 0)));
    const auto find = [&]() -> const PictureFormat* {
        const auto matches = [&](const FilePattern& pattern) { return Matches(pattern, data); };
        const auto found = std::ranges::find_if(
            formats, [&](const PictureFormat& format) { return std::ranges::any_of(format.patterns, matches); });
        return found != formats.end() ? &*found : nullptr;
    };
    const PictureFormat* format = find();
    const std::vector<uint8_t> unpacked =
        format && IsPacked(data) ? UnpackBeginning(data, data.size()) : std::vector<uint8_t>();
    if (format && IsPacked(data))
    {
        // Drawings are often packed, but so are many other things.
        data = unpacked;
        format = find();
        const bool isDrawing = format && (format->codec == AV_CODEC_ID_SVG || format->kind == PictureKind::Metafile);
        format = isDrawing ? format : nullptr;
    }
    if (!format || format->codec != AV_CODEC_ID_SVG)
    {
        return format;
    }
    // Drawings are written in the same language as many other files, such as books. Their first element says what they
    // are, and some have long remarks in front of it.
    std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    std::vector<uint8_t> more;
    if (HasOnlyRemarks(text) && unpacked.empty())
    {
        constexpr size_t kLongest = 65'536;
        more.resize(kLongest);
        const int length = avio_read(input.Context(), more.data(), static_cast<int>(more.size()));
        avio_seek(input.Context(), 0, SEEK_SET);
        text = {reinterpret_cast<const char*>(more.data()), static_cast<size_t>(std::max(length, 0))};
    }
    const std::string_view name = NameOfRoot(text);
    return name.empty() || name == "svg" ? format : nullptr;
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
    case PictureKind::Metafile:
    {
        const PacketPtr file = ReadWhole(*input);
        return OpenMetafile({file->data, static_cast<size_t>(file->size)});
    }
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
