#include "pch.h"

#include "image/dicom_reader.h"
#include "image/color_profile.h"
#include "image/raw_tile.h"
#include "image/thumbnail_provider.h"

#include <bit>
#include <cmath>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{
namespace
{

wil::com_ptr<IStream> ToStream(std::span<const uint8_t> data)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);
    return stream;
}

FramePtr NewFrame(const DicomPicture& picture, AVPixelFormat format, AVColorRange range = AVCOL_RANGE_JPEG)
{
    FramePtr frame = AllocateFrame();
    frame->format = format;
    frame->width = picture.width;
    frame->height = picture.height;
    frame->color_range = range;
    frame->colorspace = format == AV_PIX_FMT_RGB24 ? AVCOL_SPC_RGB : AVCOL_SPC_SMPTE170M;
    ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    return frame;
}

// --- What is stored ------------------------------------------------------------------------------------------------

// The numbers of all pixels, with the channels next to each other.
using Numbers = std::vector<float>;

size_t SizeOf(const DicomPicture& picture) noexcept
{
    return static_cast<size_t>(picture.width) * picture.height * picture.channels;
}

// Only some of the bits belong to a number. The first of them may be its sign.
float Extract(uint64_t bits, const DicomPicture& picture, int lowestBit) noexcept
{
    const int unused = 64 - picture.storedBits;
    const uint64_t shifted = bits >> lowestBit << unused;
    return picture.isSigned ? static_cast<float>(static_cast<int64_t>(shifted) >> unused)
                            : static_cast<float>(shifted >> unused);
}

Numbers Unpack(std::span<const uint8_t> data, const DicomPicture& picture)
{
    Numbers numbers(SizeOf(picture));
    const size_t pixels = size_t{1} * picture.width * picture.height;
    const auto channels = static_cast<size_t>(picture.channels);
    const size_t bytes = static_cast<size_t>(picture.allocatedBits) / 8;
    const int lowestBit = picture.highestBit + 1 - picture.storedBits;
    for (size_t i = 0; i < numbers.size(); ++i)
    {
        float& number = numbers[picture.isPlanar ? i % pixels * channels + i / pixels : i];
        if (bytes == 0)
        {
            number = i / 8 < data.size() ? static_cast<float>(data[i / 8] >> i % 8 & 1) : 0.0f;
            continue;
        }
        if ((i + 1) * bytes > data.size())
        {
            break; // the end is missing
        }
        uint64_t bits = 0;
        for (size_t k = 0; k < bytes; ++k)
        {
            bits = bits << 8 | data[i * bytes + (picture.isLittleEndian ? bytes - 1 - k : k)];
        }
        number = !picture.isReal ? Extract(bits, picture, lowestBit)
                 : bytes == 8    ? static_cast<float>(std::bit_cast<double>(bits))
                                 : std::bit_cast<float>(static_cast<uint32_t>(bits));
    }
    return numbers;
}

// First come all of the highest bytes of the first channel, then the ones below them, and so on. In each of these,
// bytes that are the same are only there once. Eight pixels with one bit each are a byte.
std::vector<uint8_t> UnpackRunLengths(std::span<const uint8_t> data, const DicomPicture& picture)
{
    constexpr size_t kHeader = 64;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, data.size() < kHeader);
    const size_t pixels = size_t{1} * picture.width * picture.height;
    const size_t count = picture.allocatedBits == 1 ? (pixels + 7) / 8 : pixels;
    const size_t bytes = (static_cast<size_t>(picture.allocatedBits) + 7) / 8;
    const size_t segments = std::min<size_t>({AV_RL32(data.data()), bytes * picture.channels, kHeader / 4 - 1});
    std::vector<uint8_t> result(count * bytes * picture.channels);
    for (size_t segment = 0; segment < segments; ++segment)
    {
        const size_t first = segment / bytes * bytes + bytes - 1 - segment % bytes;
        size_t place = AV_RL32(data.data() + 4 * (segment + 1));
        for (size_t i = 0; i < count && place + 1 < data.size();)
        {
            constexpr uint8_t kNothing = 128;
            const uint8_t code = data[place++];
            const bool isRun = code > kNothing;
            const size_t length = code == kNothing ? 0 : isRun ? 257 - code : size_t{code} + 1;
            for (size_t k = 0; k < length && i < count && place < data.size(); ++k, ++i)
            {
                result[i * bytes * picture.channels + first] = data[place];
                place += isRun ? 0 : 1;
            }
            place += isRun ? 1 : 0;
        }
    }
    return result;
}

struct Decoded
{
    FramePtr frame;
    int shift = 0; // the decoders make numbers larger that have fewer bits than there is room for
};

Decoded DecodeWith(AVCodecID name, std::span<const uint8_t> data)
{
    const AVCodec* codec = avcodec_find_decoder(name);
    THROW_HR_IF_NULL(WINCODEC_ERR_UNSUPPORTEDOPERATION, codec);
    const CodecContextPtr context(avcodec_alloc_context3(codec));
    THROW_IF_NULL_ALLOC(context.get());
    context->thread_count = 1;
    ThrowIfAvFailed(avcodec_open2(context.get(), codec, nullptr));
    const PacketPtr packet = AllocatePacket();
    ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(data.size())));
    std::ranges::copy(data, packet->data);
    ThrowIfAvFailed(avcodec_send_packet(context.get(), packet.get()));
    avcodec_send_packet(context.get(), nullptr);
    Decoded result{.frame = AllocateFrame()};
    ThrowIfAvFailed(avcodec_receive_frame(context.get(), result.frame.get()));
    const AVPixFmtDescriptor* format = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(result.frame->format));
    THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, format);
    const int used = context->bits_per_raw_sample;
    result.shift = used > 0 ? std::max(format->comp[0].depth - used, 0) : 0;
    return result;
}

// The decoder for JPEG 2000 has no place for negative numbers, so they are declared to be positive. Then all of them
// are too large by the number that this returns.
int MakePositive(std::span<uint8_t> data) noexcept
{
    constexpr std::array<uint8_t, 4> kBeginning = {0xff, 0x4f, 0xff, 0x51};
    constexpr ptrdiff_t kCount = 40; // of the channels. Then there are three bytes for each.
    const auto header = std::ranges::search(data, kBeginning).begin();
    if (data.end() - header <= kCount + 2)
    {
        return 0;
    }
    int excess = 0;
    const int channels = AV_RB16(&header[kCount]);
    for (ptrdiff_t place = kCount + 2; place < kCount + 2 + 3 * channels && place < data.end() - header; place += 3)
    {
        constexpr uint8_t kHasSign = 0x80;
        const int bits = (header[place] & ~kHasSign) + 1;
        excess = (header[place] & kHasSign) != 0 && bits <= 16 ? 1 << (bits - 1) : excess;
        header[place] &= static_cast<uint8_t>(~kHasSign);
    }
    return excess;
}

bool HasColors(const AVFrame& frame) noexcept
{
    return av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format))->nb_components >= 3;
}

Numbers ReadGrey(const Decoded& decoded, const DicomPicture& picture, int excess)
{
    const AVFrame& frame = *decoded.frame;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, frame.width != picture.width || frame.height != picture.height);
    const bool isWide = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format))->comp[0].depth > 8;
    Numbers numbers;
    numbers.reserve(SizeOf(picture));
    for (int y = 0; y < frame.height; ++y)
    {
        const uint8_t* const row = frame.data[0] + ptrdiff_t{frame.linesize[0]} * y;
        for (int x = 0; x < frame.width; ++x)
        {
            const int bits = isWide ? AV_RN16(row + 2 * x) : row[x];
            numbers.push_back(Extract(static_cast<uint64_t>((bits >> decoded.shift) - excess), picture, 0));
        }
    }
    return numbers;
}

// --- What it looks like --------------------------------------------------------------------------------------------

double LookUp(const DicomTable& table, double number) noexcept
{
    // What is no number is at the beginning.
    const double place = number - table.first;
    const auto last = static_cast<double>(table.entries.size() - 1);
    return table.entries[place > 0 ? static_cast<size_t>(std::min(place, last)) : 0];
}

// Turns what was measured into brightness, from 0 to 1.
class Window
{
public:
    Window(const DicomPicture& picture, const Numbers& numbers) : m_picture(picture)
    {
        if (picture.middle && picture.range > 0)
        {
            // Whole numbers are counted, from the middle of the first to the middle of the last.
            const double half = picture.isReal || picture.range <= 1 ? 0 : 0.5;
            m_length = picture.range - 2 * half;
            m_darkest = *picture.middle - half - m_length / 2;
            return;
        }
        if (picture.allocatedBits == 8 && !picture.isSigned && picture.slope == 1 && picture.intercept == 0)
        {
            m_length = (1 << picture.storedBits) - 1; // made for a screen
            return;
        }
        // Otherwise there are shades for nearly all of the numbers. A few can be far away from the others.
        constexpr size_t kEnough = 100'000;
        constexpr size_t kFew = 500; // one of so many
        std::vector<double> some;
        for (size_t i = 0; i < numbers.size(); i += numbers.size() / kEnough + 1)
        {
            if (!IsOutside(numbers[i]) && std::isfinite(numbers[i]))
            {
                some.push_back(Measured(numbers[i]));
            }
        }
        if (some.empty())
        {
            return;
        }
        std::ranges::sort(some);
        const size_t few = some.size() / kFew;
        const bool isEnough = some[few] < some[some.size() - 1 - few];
        m_darkest = isEnough ? some[few] : some.front();
        m_length = std::max((isEnough ? some[some.size() - 1 - few] : some.back()) - m_darkest, 1e-30);
    }

    bool IsOutside(float number) const noexcept
    {
        return m_picture.padding && number == static_cast<float>(*m_picture.padding);
    }

    double Brightness(float number) const noexcept
    {
        const double measured = Measured(number);
        const DicomTable& table = m_picture.brightness;
        const double brightness = table.entries.empty() ? (measured - m_darkest) / m_length
                                                        : LookUp(table, measured) / ((1 << table.bits) - 1);
        return std::clamp(std::isfinite(brightness) ? brightness : 0.0, 0.0, 1.0);
    }

private:
    double Measured(float number) const noexcept
    {
        return m_picture.meaning.entries.empty() ? number * m_picture.slope + m_picture.intercept
                                                 : LookUp(m_picture.meaning, number);
    }

    const DicomPicture& m_picture;
    double m_darkest = 0;
    double m_length = 1;
};

FramePtr ShowGrey(const Numbers& numbers, const DicomPicture& picture)
{
    const Window window(picture, numbers);
    const bool isNegative = picture.colors == "MONOCHROME1"; // the highest number is black
    FramePtr frame = NewFrame(picture, AV_PIX_FMT_GRAY8);
    WorkOnRows(picture.height, [&](int first, int last) noexcept {
        for (int y = first; y < last; ++y)
        {
            const float* const source = numbers.data() + size_t{1} * picture.width * y;
            uint8_t* const target = frame->data[0] + ptrdiff_t{frame->linesize[0]} * y;
            for (int x = 0; x < picture.width; ++x)
            {
                const double brightness = window.Brightness(source[x]);
                const double shown = window.IsOutside(source[x]) ? 0 : isNegative ? 1 - brightness : brightness;
                target[x] = static_cast<uint8_t>(shown * 255 + 0.5);
            }
        }
    });
    return frame;
}

FramePtr ShowPalette(const Numbers& numbers, const DicomPicture& picture)
{
    std::array<int, 3> bits{};
    for (size_t channel = 0; channel < bits.size(); ++channel)
    {
        const std::vector<uint16_t>& entries = picture.palette[channel].entries;
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, entries.empty());
        // Not all programs that write eight bits say so.
        bits[channel] = *std::ranges::max_element(entries) > 255 ? picture.palette[channel].bits : 8;
    }
    FramePtr frame = NewFrame(picture, AV_PIX_FMT_RGB24);
    for (int y = 0; y < picture.height; ++y)
    {
        uint8_t* target = frame->data[0] + ptrdiff_t{frame->linesize[0]} * y;
        for (int x = 0; x < picture.width; ++x)
        {
            const float number = numbers[size_t{1} * picture.width * y + x];
            for (size_t channel = 0; channel < bits.size(); ++channel)
            {
                const auto entry = static_cast<unsigned>(LookUp(picture.palette[channel], number));
                *target++ = static_cast<uint8_t>(entry >> std::max(bits[channel] - 8, 0));
            }
        }
    }
    return frame;
}

bool IsRgb(const DicomPicture& picture) noexcept
{
    return !picture.colors.starts_with("YBR_FULL") && !picture.colors.starts_with("YBR_PARTIAL");
}

AVColorRange RangeOf(const DicomPicture& picture) noexcept
{
    return picture.colors.starts_with("YBR_PARTIAL") ? AVCOL_RANGE_MPEG : AVCOL_RANGE_JPEG;
}

FramePtr ShowColors(const Numbers& numbers, const DicomPicture& picture)
{
    const bool isRgb = IsRgb(picture);
    const float highest = std::exp2(static_cast<float>(picture.storedBits)) - 1;
    FramePtr frame = NewFrame(picture, isRgb ? AV_PIX_FMT_RGB24 : AV_PIX_FMT_YUV444P, RangeOf(picture));
    const float* source = numbers.data();
    for (int y = 0; y < picture.height; ++y)
    {
        for (int x = 0; x < picture.width; ++x, source += picture.channels)
        {
            for (int channel = 0; channel < 3; ++channel)
            {
                const float share = std::clamp(source[channel] / highest, 0.0f, 1.0f);
                const auto value = static_cast<uint8_t>(share * 255 + 0.5f);
                if (isRgb)
                {
                    frame->data[0][ptrdiff_t{frame->linesize[0]} * y + 3 * x + channel] = value;
                }
                else
                {
                    frame->data[channel][ptrdiff_t{frame->linesize[channel]} * y + x] = value;
                }
            }
        }
    }
    return frame;
}

// Two pixels, and then the two numbers for the colour of both.
FramePtr ShowHalfColors(std::span<const uint8_t> data, const DicomPicture& picture)
{
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, picture.allocatedBits != 8);
    FramePtr frame = NewFrame(picture, AV_PIX_FMT_YUV422P, RangeOf(picture));
    const auto byteAt = [&](size_t place) { return place < data.size() ? data[place] : uint8_t{0}; };
    for (int y = 0; y < picture.height; ++y)
    {
        for (int x = 0; x < picture.width; ++x)
        {
            const size_t place = 2 * (size_t{1} * picture.width * y + (x & ~1));
            frame->data[0][ptrdiff_t{frame->linesize[0]} * y + x] = byteAt(place + (x & 1));
            const int channel = 1 + (x & 1);
            const int column = std::min(x / 2, (picture.width + 1) / 2 - 1);
            frame->data[channel][ptrdiff_t{frame->linesize[channel]} * y + column] = byteAt(place + 2 + (x & 1));
        }
    }
    return frame;
}

// Whether a JPEG file says itself what its colours mean. Otherwise the decoder takes them for brightness and two
// numbers for the colour.
bool TellsColors(std::span<const uint8_t> data) noexcept
{
    constexpr uint8_t kScan = 0xda;
    const auto begins = [](std::span<const uint8_t> content, std::string_view name) {
        return content.size() >= name.size() && std::equal(name.begin(), name.end(), content.begin());
    };
    for (size_t place = 2; place + 4 <= data.size() && data[place] == 0xff && data[place + 1] != kScan;)
    {
        constexpr size_t kAdobeLength = 12; // The last byte tells the colours, and some programs have left it out.
        const size_t length = AV_RB16(data.data() + place + 2);
        const auto content =
            data.subspan(place + 4, std::min(std::max<size_t>(length, 2) - 2, data.size() - place - 4));
        if (begins(content, "JFIF") || (begins(content, "Adobe") && content.size() >= kAdobeLength))
        {
            return true;
        }
        place += 2 + length;
    }
    return false;
}

// What the decoders take for red, green and blue can be something else as well.
FramePtr CorrectColors(FramePtr frame, std::span<const uint8_t> data, const DicomPicture& picture)
{
    if (picture.coding == DicomCoding::Jpeg)
    {
        const bool isWhole = frame->format == AV_PIX_FMT_YUVJ444P || frame->format == AV_PIX_FMT_YUV444P;
        if (picture.colors == "RGB" && isWhole && !TellsColors(data))
        {
            frame->format = AV_PIX_FMT_GBRP;
            frame->colorspace = AVCOL_SPC_RGB;
            std::rotate(frame->data, frame->data + 1, frame->data + 3);
            std::rotate(frame->linesize, frame->linesize + 1, frame->linesize + 3);
        }
        return frame;
    }
    if (IsRgb(picture) || frame->format != AV_PIX_FMT_RGB24)
    {
        return frame;
    }
    FramePtr result = NewFrame(picture, AV_PIX_FMT_YUV444P, RangeOf(picture));
    for (int y = 0; y < std::min(frame->height, picture.height); ++y)
    {
        for (int x = 0; x < 3 * std::min(frame->width, picture.width); ++x)
        {
            const int channel = x % 3;
            result->data[channel][ptrdiff_t{result->linesize[channel]} * y + x / 3] =
                frame->data[0][ptrdiff_t{frame->linesize[0]} * y + x];
        }
    }
    return result;
}

FramePtr Show(std::vector<uint8_t> data, const DicomPicture& picture)
{
    Numbers numbers;
    switch (picture.coding)
    {
    case DicomCoding::Plain:
    case DicomCoding::Deflated:
        if (picture.HasHalfColors())
        {
            return ShowHalfColors(data, picture);
        }
        numbers = Unpack(data, picture);
        break;
    case DicomCoding::RunLengths:
    {
        DicomPicture unpacked = picture;
        unpacked.isPlanar = false;
        unpacked.isLittleEndian = true;
        numbers = Unpack(UnpackRunLengths(data, picture), unpacked);
        break;
    }
    case DicomCoding::LosslessJpeg:
    case DicomCoding::JpegXl:
    {
        constexpr int kJpeg = 7;
        constexpr int kJpegXl = 52546;
        numbers = ReadRawTile({.compression = picture.coding == DicomCoding::JpegXl ? kJpegXl : kJpeg,
                               .width = picture.width,
                               .height = picture.height,
                               .channels = picture.channels,
                               .bits = picture.storedBits},
                              data);
        for (float& number : numbers)
        {
            number = Extract(static_cast<uint64_t>(std::max(number + 0.5f, 0.0f)), picture, 0);
        }
        break;
    }
    default:
    {
        const int excess = picture.coding == DicomCoding::Jpeg2000 ? MakePositive(data) : 0;
        Decoded decoded = DecodeWith(picture.coding == DicomCoding::Jpeg     ? AV_CODEC_ID_MJPEG
                                     : picture.coding == DicomCoding::JpegLs ? AV_CODEC_ID_JPEGLS
                                                                             : AV_CODEC_ID_JPEG2000,
                                     data);
        if (HasColors(*decoded.frame))
        {
            return CorrectColors(std::move(decoded.frame), data, picture);
        }
        numbers = ReadGrey(decoded, picture, excess);
        break;
    }
    }
    if (picture.channels >= 3)
    {
        return ShowColors(numbers, picture);
    }
    return picture.colors.starts_with("PALETTE") ? ShowPalette(numbers, picture) : ShowGrey(numbers, picture);
}

bool IsFilm(DicomCoding coding) noexcept
{
    return coding == DicomCoding::Mpeg2 || coding == DicomCoding::H264 || coding == DicomCoding::Hevc;
}

} // namespace

DicomReader::DicomReader(std::unique_ptr<InputStream> input) : m_file(std::move(input))
{
    constexpr int kLargestFilm = 4096;
    const DicomPicture& picture = m_file.Description();
    if (IsFilm(picture.coding))
    {
        m_film = CreateThumbnail(ToStream(m_file.Read(0)).get(), L"", kLargestFilm);
        m_width = m_film->width;
        m_height = m_film->height;
        return;
    }
    if (IsRgbProfile(picture.profile))
    {
        m_iccProfile = picture.profile;
    }
    constexpr double kTolerance = 0.01;
    constexpr double kMost = 16;
    const double shape = std::clamp(picture.pixelSize[1] / picture.pixelSize[0], 1 / kMost, kMost);
    const bool isSquare = std::abs(shape - 1) < kTolerance;
    m_width = static_cast<int>(std::lround(picture.width * (isSquare ? 1.0 : std::max(shape, 1.0))));
    m_height = static_cast<int>(std::lround(picture.height * (isSquare ? 1.0 : std::max(1 / shape, 1.0))));
}

// In a scan, that is where the most can be seen. The end of a file may be missing.
std::vector<uint8_t> DicomReader::ReadData() const
{
    const int middle = m_file.Description().count / 2;
    try
    {
        return m_file.Read(middle);
    }
    catch (const wil::ResultException&)
    {
        return middle > 0 ? m_file.Read(0) : throw;
    }
}

Picture DicomReader::Decode(int maxSize)
{
    if (m_film)
    {
        const auto stream = ToStream(m_file.Read(0));
        return maxSize == 0 ? *m_film : CreateThumbnail(stream.get(), L"", maxSize);
    }
    const FramePtr frame = Show(ReadData(), m_file.Description());
    return RenderPicture(*frame, {
                                     .maxSize = maxSize,
                                     .width = m_width,
                                     .height = m_height,
                                     .isStillImage = true,
                                     .hasProfile = !m_iccProfile.empty(),
                                 });
}

} // namespace lc
