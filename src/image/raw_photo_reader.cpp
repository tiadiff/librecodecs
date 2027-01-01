#include "pch.h"

#include "image/raw_photo_reader.h"
#include "image/color_profile.h"
#include "image/jxl_reader.h"
#include "image/noise.h"

#include <cmath>

#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{
namespace
{

Orientation FromExif(int number) noexcept
{
    constexpr Orientation kOrientations[] = {
        {1, 0, 0, 1},   // upright
        {-1, 0, 0, 1},  // mirrored
        {-1, 0, 0, -1}, // upside down
        {1, 0, 0, -1},  // upside down and mirrored
        {0, 1, 1, 0},   // the rest lies on its side
        {0, -1, 1, 0},  //
        {0, -1, -1, 0}, //
        {0, 1, -1, 0},
    };
    return number >= 1 && number <= 8 ? kOrientations[number - 1] : Orientation{};
}

FramePtr DecodeJpeg(std::span<const uint8_t> data, int reduction, int maxPixels = 0)
{
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    THROW_HR_IF_NULL(WINCODEC_ERR_UNSUPPORTEDOPERATION, codec);
    const CodecContextPtr context(avcodec_alloc_context3(codec));
    THROW_IF_NULL_ALLOC(context.get());
    context->thread_count = 1;
    if (maxPixels > 0)
    {
        context->max_pixels = maxPixels;
    }
    context->lowres = std::min<int>(reduction, codec->max_lowres);
    ThrowIfAvFailed(avcodec_open2(context.get(), codec, nullptr));

    const PacketPtr packet = AllocatePacket();
    ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(data.size())));
    std::ranges::copy(data, packet->data);
    ThrowIfAvFailed(avcodec_send_packet(context.get(), packet.get()));
    avcodec_send_packet(context.get(), nullptr);
    FramePtr frame = AllocateFrame();
    ThrowIfAvFailed(avcodec_receive_frame(context.get(), frame.get()));
    return frame;
}

// A camera file can contain a single white JPEG block with the real thumbnail in its Exif directory.
// Use only the JPEG explicitly identified there, not other images that happen to occur inside the metadata.
std::optional<Picture> ExifThumbnail(const EmbeddedPhoto& photo, RenderOptions options)
{
    constexpr uint16_t kCompression = 259;
    constexpr uint16_t kOrientation = 274;
    constexpr uint16_t kJpegOffset = 513;
    constexpr uint16_t kJpegSize = 514;
    constexpr uint16_t kLong = 4;
    constexpr int kJpeg = 6;
    constexpr int kMostPixels = 1024 * 1024;

    const TiffFile file(photo.exif);
    const auto main = file.ReadDirectory(file.FirstDirectory());
    if (!main.next || main.next == file.FirstDirectory())
    {
        return std::nullopt;
    }
    const auto thumbnail = file.ReadDirectory(main.next);
    const auto* place = thumbnail.Find(kJpegOffset);
    const auto* size = thumbnail.Find(kJpegSize);
    if (!place || !size || place->type != kLong || size->type != kLong || place->count != 1 || size->count != 1 ||
        file.ReadWholeNumber(thumbnail, kCompression) != kJpeg)
    {
        return std::nullopt;
    }
    const size_t offset = file.PlaceOf(*place);
    size_t length = file.PlaceOf(*size);
    if (offset > photo.exif.size() || length < 4 || length > photo.exif.size() - offset)
    {
        return std::nullopt;
    }
    // Some cameras include zero padding after the end marker in JPEGInterchangeFormatLength.
    while (length > 4 && photo.exif[offset + length - 1] == 0)
    {
        --length;
    }
    const auto bytes = std::span(photo.exif).subspan(offset, length);
    if (bytes[0] != 0xff || bytes[1] != 0xd8 || bytes[length - 2] != 0xff || bytes[length - 1] != 0xd9)
    {
        return std::nullopt;
    }
    const FramePtr frame = DecodeJpeg(bytes, 0, kMostPixels);
    if (frame->width <= photo.width || frame->height <= photo.height)
    {
        return std::nullopt;
    }
    const int turn = file.ReadWholeNumber(thumbnail, kOrientation);
    if (turn >= 1 && turn <= 8)
    {
        options.orientation = FromExif(turn);
    }
    return RenderPicture(*frame, options);
}

LightPicture TurnLight(const LightPicture& source, const Orientation& orientation)
{
    LightPicture result{
        .width = orientation.SwapsSides() ? source.height : source.width,
        .height = orientation.SwapsSides() ? source.width : source.height,
        .values = std::vector<float>(source.values.size()),
    };
    for (int y = 0; y < source.height; ++y)
    {
        for (int x = 0; x < source.width; ++x)
        {
            const int column = orientation.xx * x + orientation.xy * y;
            const int row = orientation.yx * x + orientation.yy * y;
            const int left = orientation.xx + orientation.xy < 0 ? result.width - 1 + column : column;
            const int top = orientation.yx + orientation.yy < 0 ? result.height - 1 + row : row;
            std::copy_n(&source.values[(size_t{1} * y * source.width + x) * 3], 3,
                        &result.values[(size_t{1} * top * result.width + left) * 3]);
        }
    }
    return result;
}

// What is missing at the end is black.
FramePtr WrapPlainPicture(std::span<const uint8_t> data, int width, int height)
{
    FramePtr frame = AllocateFrame();
    frame->format = AV_PIX_FMT_RGB24;
    frame->width = width;
    frame->height = height;
    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    const size_t stride = size_t{3} * static_cast<size_t>(width);
    for (size_t y = 0; y < static_cast<size_t>(height); ++y)
    {
        uint8_t* row = frame->data[0] + frame->linesize[0] * static_cast<ptrdiff_t>(y);
        std::fill_n(row, stride, uint8_t{0});
        if (y * stride < data.size())
        {
            std::ranges::copy(data.subspan(y * stride, std::min(stride, data.size() - y * stride)), row);
        }
    }
    return frame;
}

} // namespace

RawPhotoReader::RawPhotoReader(std::unique_ptr<InputStream> input, int maxSize)
    : m_input(std::move(input)), m_file(*m_input), m_orientation(FromExif(m_file.Orientation()))
{
    const std::vector<EmbeddedPhoto>& photos = m_file.Photos();
    const Negative* negative = m_file.Undeveloped();
    const EmbeddedPhoto best = negative ? EmbeddedPhoto{.width = negative->Width(), .height = negative->Height()}
                               : photos.empty() ? EmbeddedPhoto{}
                                                : photos.front();
    const int longer = std::max(best.width, best.height);
    const bool isEnough = maxSize > 0 && longer >= maxSize;
    if (!negative && !isEnough && m_file.MayHaveMore())
    {
        try
        {
            auto sensor = std::make_unique<SensorPhoto>(*m_input);
            constexpr double kMore = 1.1;
            if (std::max(sensor->Width(), sensor->Height()) > longer * kMore)
            {
                m_sensor = std::move(sensor);
            }
        }
        CATCH_LOG(); // a small photo is better than none
    }
    THROW_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !negative && !m_sensor && photos.empty());
    const int width = m_sensor ? m_sensor->Width() : best.width;
    const int height = m_sensor ? m_sensor->Height() : best.height;
    const bool isTurned = m_sensor ? FromExif(m_sensor->Orientation()).SwapsSides() : m_orientation.SwapsSides();
    m_width = isTurned ? height : width;
    m_height = isTurned ? width : height;
    m_exif = m_file.Exif();
    if (!negative && !m_sensor) // our own photos have the ordinary colours
    {
        m_iccProfile = ProfileOf(best);
    }
}

// Empty when it has the ordinary colours.
std::vector<uint8_t> RawPhotoReader::ProfileOf(const EmbeddedPhoto& photo) const
{
    return IsRgbProfile(photo.profile) ? photo.profile
           : m_file.IsAdobeRgb()       ? MakeAdobeRgbProfile()
                                       : std::vector<uint8_t>{};
}

// For a thumbnail, one of the smaller photos does as well, and takes much less time.
const EmbeddedPhoto& RawPhotoReader::Choose(int maxSize) const noexcept
{
    const std::vector<EmbeddedPhoto>& photos = m_file.Photos();
    const EmbeddedPhoto* choice = &photos.front();
    for (const EmbeddedPhoto& photo : photos)
    {
        // Some have black bars, because all of them have the same size.
        const double shape = (double{1} * photo.width * choice->height) / (double{1} * photo.height * choice->width);
        constexpr double kTolerance = 0.02;
        if (maxSize > 0 && std::max(photo.width, photo.height) >= maxSize && std::abs(shape - 1) < kTolerance &&
            photo.profile == choice->profile)
        {
            choice = &photo;
        }
    }
    return *choice;
}

std::vector<uint8_t> RawPhotoReader::ReadPhoto(const EmbeddedPhoto& photo) const
{
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), photo.size > INT_MAX - AV_INPUT_BUFFER_PADDING_SIZE);
    AVIOContext* file = m_input->Context();
    std::vector<uint8_t> data(static_cast<size_t>(photo.size));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, data.empty() || avio_seek(file, photo.place, SEEK_SET) < 0);
    const int read = ThrowIfAvFailed(avio_read(file, data.data(), static_cast<int>(photo.size)));
    data.resize(static_cast<size_t>(read)); // the end may be missing
    return data;
}

Picture RawPhotoReader::DecodePhoto(const EmbeddedPhoto& photo, const RenderOptions& options) const
{
    std::vector<uint8_t> data = ReadPhoto(photo);
    if (photo.coding == PhotoCoding::JpegXl)
    {
        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
        THROW_IF_NULL_ALLOC(stream);
        return Turn(JxlReader(InputStream::Create(stream.get())).Decode(options.maxSize), options.orientation);
    }
    if (photo.coding == PhotoCoding::Plain)
    {
        return RenderPicture(*WrapPlainPicture(data, photo.width, photo.height), options);
    }
    // The decoder can leave out details that nobody would see.
    int reduction = 0;
    while (options.maxSize > 0 && std::max(photo.width, photo.height) >> (reduction + 1) >= options.maxSize)
    {
        ++reduction;
    }
    data.front() = 0xff; // not all cameras have written this
    return RenderPicture(*DecodeJpeg(data, reduction), options);
}

// The photo that the camera has made. It may have to stand in for a larger one.
Picture RawPhotoReader::DecodeFinished(const EmbeddedPhoto& photo, int maxSize) const
{
    const std::vector<uint8_t> profile = ProfileOf(photo);
    RenderOptions options{
        .orientation = m_orientation,
        .maxSize = maxSize,
        .isStillImage = true,
        .hasProfile = !profile.empty(),
    };
    if (maxSize == 0)
    {
        options.width = m_orientation.SwapsSides() ? m_height : m_width;
        options.height = m_orientation.SwapsSides() ? m_width : m_height;
    }
    // Do not substitute a thumbnail for a full frame, even if the frame is a placeholder.
    constexpr int kBlock = 8;
    if (maxSize > kBlock && photo.coding == PhotoCoding::Jpeg && photo.width <= kBlock && photo.height <= kBlock &&
        !photo.exif.empty() && profile.empty())
    {
        try
        {
            if (auto preview = ExifThumbnail(photo, options))
            {
                return std::move(*preview);
            }
        }
        CATCH_LOG(); // broken thumbnail: keep the primary image
    }
    Picture picture = DecodePhoto(photo, options);
    if (!profile.empty() && m_iccProfile.empty())
    {
        try
        {
            ConvertToSrgb(picture, profile);
        }
        CATCH_LOG(); // slightly wrong colours are better than none
    }
    return picture;
}

// The same as numbers that are in proportion to the light. It is not turned.
LightPicture RawPhotoReader::ReadLight(const EmbeddedPhoto& photo, int maxSize) const
{
    const std::vector<uint8_t> profile = ProfileOf(photo);
    Picture picture = DecodePhoto(photo, {.maxSize = maxSize, .isStillImage = true, .hasProfile = !profile.empty()});
    if (!profile.empty())
    {
        ConvertToSrgb(picture, profile);
    }
    static const std::array<float, 256> light = [] {
        std::array<float, 256> numbers{};
        for (size_t i = 0; i < numbers.size(); ++i)
        {
            const double number = static_cast<double>(i) / 255;
            numbers[i] =
                static_cast<float>(number <= 0.04045 ? number / 12.92 : std::pow((number + 0.055) / 1.055, 2.4));
        }
        return numbers;
    }();
    LightPicture result{.width = picture.width, .height = picture.height};
    result.values.resize(size_t{3} * picture.width * picture.height);
    for (size_t i = 0; i < result.values.size(); ++i)
    {
        result.values[i] = light[picture.pixels[i / 3 * 4 + 2 - i % 3]]; // blue comes first there
    }
    return result;
}

Picture RawPhotoReader::DevelopSensor(int maxSize) const
{
    const Orientation orientation = FromExif(m_sensor->Orientation());
    Negative negative(m_sensor->Read());
    CameraLook look;
    if (!m_file.Photos().empty())
    {
        constexpr int kCompared = 512;
        const LightPicture finished = ReadLight(Choose(kCompared), kCompared);
        LightPicture seen = negative.Shrink(kCompared);
        const bool isUpright = seen.width > seen.height;
        if (seen.width != seen.height && finished.width != finished.height &&
            isUpright != finished.width > finished.height)
        {
            seen = TurnLight(seen, orientation); // the camera has already done that with its photo
        }
        look = FindLook(seen, negative.Colors(), finished);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !look.IsConvincing());
        negative.SetLook(look);
    }
    FramePtr photo = negative.Develop(maxSize, true);
    float noise = 0;
    if (FramePtr clean = ReduceNoise(*photo, &noise))
    {
        photo = std::move(clean);
    }
    if (!m_file.Photos().empty())
    {
        // When there was very little light, cameras make more of it than we do. If theirs is not much smaller, it is
        // the better one.
        const EmbeddedPhoto& finished = m_file.Photos().front();
        constexpr float kSevere = 5;
        const int longer = std::max(m_sensor->Width(), m_sensor->Height());
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, noise > kSevere && 2 * std::max(finished.width, finished.height) > longer);
    }
    if (look.ChangesShape())
    {
        photo = Straighten(*photo, look);
    }
    RenderOptions options{.orientation = orientation, .maxSize = maxSize, .isStillImage = true};
    if (maxSize == 0)
    {
        options.width = m_sensor->Width();
        options.height = m_sensor->Height();
    }
    return RenderPicture(*photo, options);
}

Picture RawPhotoReader::Decode(int maxSize)
{
    const Negative* negative = m_file.Undeveloped();
    const EmbeddedPhoto* photo = m_file.Photos().empty() ? nullptr : &Choose(maxSize);
    if ((negative || m_sensor) && (!photo || maxSize == 0 || std::max(photo->width, photo->height) < maxSize))
    {
        try
        {
            return m_sensor ? DevelopSensor(maxSize)
                            : RenderPicture(*negative->Develop(maxSize, !photo),
                                            {.orientation = m_orientation, .maxSize = maxSize, .isStillImage = true});
        }
        catch (...)
        {
            if (!photo)
            {
                throw;
            }
            LOG_CAUGHT_EXCEPTION(); // The end of the file may be missing, and the photo is usually at its beginning.
        }
    }
    return DecodeFinished(*photo, maxSize);
}

} // namespace lc
