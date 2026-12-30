#include "pch.h"

#include "image/raw_photo_reader.h"
#include "image/color_profile.h"
#include "image/jxl_reader.h"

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

FramePtr DecodeJpeg(std::span<const uint8_t> data, int reduction)
{
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    THROW_HR_IF_NULL(WINCODEC_ERR_UNSUPPORTEDOPERATION, codec);
    const CodecContextPtr context(avcodec_alloc_context3(codec));
    THROW_IF_NULL_ALLOC(context.get());
    context->thread_count = 1;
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

RawPhotoReader::RawPhotoReader(std::unique_ptr<InputStream> input)
    : m_input(std::move(input)), m_file(*m_input), m_orientation(FromExif(m_file.Orientation()))
{
    const Negative* negative = m_file.Undeveloped();
    const EmbeddedPhoto best =
        negative ? EmbeddedPhoto{.width = negative->Width(), .height = negative->Height()} : m_file.Photos().front();
    m_width = m_orientation.SwapsSides() ? best.height : best.width;
    m_height = m_orientation.SwapsSides() ? best.width : best.height;
    m_exif = m_file.Exif();
    if (negative)
    {
        return; // our photos have the ordinary colours
    }
    if (IsRgbProfile(best.profile))
    {
        m_iccProfile = best.profile;
    }
    else if (m_file.IsAdobeRgb())
    {
        m_iccProfile = MakeAdobeRgbProfile();
    }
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

Picture RawPhotoReader::DecodePhoto(const EmbeddedPhoto& photo, int maxSize) const
{
    std::vector<uint8_t> data = ReadPhoto(photo);
    if (photo.coding == PhotoCoding::JpegXl)
    {
        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
        THROW_IF_NULL_ALLOC(stream);
        return Turn(JxlReader(InputStream::Create(stream.get())).Decode(maxSize), m_orientation);
    }
    // The decoder can leave out details that nobody would see.
    int reduction = 0;
    while (maxSize > 0 && std::max(photo.width, photo.height) >> (reduction + 1) >= maxSize)
    {
        ++reduction;
    }
    RenderOptions options{
        .orientation = m_orientation,
        .maxSize = maxSize,
        .isStillImage = true,
        .hasProfile = !m_iccProfile.empty(),
    };
    if (maxSize == 0)
    {
        options.width = m_orientation.SwapsSides() ? m_height : m_width; // It may stand in for a larger one.
        options.height = m_orientation.SwapsSides() ? m_width : m_height;
    }
    if (photo.coding == PhotoCoding::Plain)
    {
        return RenderPicture(*WrapPlainPicture(data, photo.width, photo.height), options);
    }
    data.front() = 0xff; // not all cameras have written this
    return RenderPicture(*DecodeJpeg(data, reduction), options);
}

Picture RawPhotoReader::Decode(int maxSize)
{
    const Negative* negative = m_file.Undeveloped();
    const EmbeddedPhoto* photo = m_file.Photos().empty() ? nullptr : &Choose(maxSize);
    if (negative && (!photo || maxSize == 0 || std::max(photo->width, photo->height) < maxSize))
    {
        try
        {
            const FramePtr developed = negative->Develop(maxSize, !photo);
            return RenderPicture(*developed, {.orientation = m_orientation, .maxSize = maxSize, .isStillImage = true});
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
    return DecodePhoto(*photo, maxSize);
}

} // namespace lc
