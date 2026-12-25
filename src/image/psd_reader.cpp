#include "pch.h"

#include "image/psd_reader.h"
#include "image/color_profile.h"
#include "image/exif.h"
#include "image/light.h"

#include <filesystem>
#include <fstream>

#include <lcms2.h>
#include <wincodec.h>

namespace lc
{
namespace
{

constexpr uint64_t kNameOfBlocks = 0x3842494d; // 8BIM

// The numbers of what is stored about the picture as a whole.
constexpr uint64_t kPreviewResource = 1036;
constexpr uint64_t kProfileResource = 1039;
constexpr uint64_t kVersionResource = 1057;
constexpr uint64_t kExifResource = 1058;

constexpr int64_t kLargestResource = 64 * 1024 * 1024;

constexpr uint32_t BlockName(const char (&text)[5]) noexcept
{
    uint32_t name = 0;
    for (size_t i = 0; i < 4; ++i)
    {
        name = name << 8 | static_cast<uint8_t>(text[i]);
    }
    return name;
}

// Each number tells how many bytes follow, or how often the next one is repeated.
void Unpack(std::span<const uint8_t> packed, std::span<uint8_t> row) noexcept
{
    size_t source = 0;
    size_t target = 0;
    while (source + 1 < packed.size() && target < row.size())
    {
        const int number = static_cast<int8_t>(packed[source++]);
        if (number >= 0)
        {
            const size_t count =
                std::min({static_cast<size_t>(number) + 1, packed.size() - source, row.size() - target});
            memcpy(row.data() + target, packed.data() + source, count);
            source += count;
            target += count;
        }
        else if (number != -128)
        {
            const size_t count = std::min(static_cast<size_t>(1 - number), row.size() - target);
            memset(row.data() + target, packed[source++], count);
            target += count;
        }
    }
}

struct DeleteTransform
{
    void operator()(void* transform) const noexcept { cmsDeleteTransform(transform); }
};
using TransformPtr = std::unique_ptr<void, DeleteTransform>;

// What inks look like in general. Windows has a profile for that, which it also uses for JPEG pictures without one.
std::vector<uint8_t> ReadInkProfile()
{
    wchar_t folder[MAX_PATH] = {};
    if (GetSystemDirectoryW(folder, ARRAYSIZE(folder)) == 0)
    {
        return {};
    }
    std::ifstream file(std::filesystem::path(folder) / L"spool\\drivers\\color\\RSWOP.icm", std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// Converts pixels of four bytes to blue, green and red, and leaves the fourth byte alone if it is not a colour.
bool Convert(AVFrame& frame, const ProfilePtr& source, uint32_t format)
{
    const ProfilePtr screen(cmsCreate_sRGBProfile());
    if (!source || !screen)
    {
        return false;
    }
    const TransformPtr transform(cmsCreateTransform(source.get(), format, screen.get(), TYPE_BGRA_8,
                                                    INTENT_RELATIVE_COLORIMETRIC,
                                                    cmsFLAGS_BLACKPOINTCOMPENSATION | cmsFLAGS_NOCACHE));
    if (!transform)
    {
        return false;
    }
    WorkOnRows(frame.height, [&](int first, int last) noexcept {
        for (int y = first; y < last; ++y)
        {
            uint8_t* row = frame.data[0] + ptrdiff_t{frame.linesize[0]} * y;
            cmsDoTransform(transform.get(), row, row, static_cast<uint32_t>(frame.width));
        }
    });
    return true;
}

template <typename Work>
void ForEachPixel(AVFrame& frame, Work work)
{
    for (int y = 0; y < frame.height; ++y)
    {
        uint8_t* pixel = frame.data[0] + ptrdiff_t{frame.linesize[0]} * y;
        for (int x = 0; x < frame.width; ++x, pixel += 4)
        {
            work(pixel);
        }
    }
}

// Photoshop lays the picture on white paper, and stores how opaque it was. This takes the paper away again. Others do
// not lay it on anything, which shows where the picture is darker than paper that shines through.
void RemovePaper(AVFrame& frame)
{
    constexpr int kTolerance = 2;
    bool isOnPaper = true;
    ForEachPixel(frame, [&](const uint8_t* pixel) {
        const int darkest = std::min({pixel[0], pixel[1], pixel[2]});
        isOnPaper = isOnPaper && darkest + pixel[3] + kTolerance >= 255;
    });
    if (!isOnPaper)
    {
        return;
    }
    ForEachPixel(frame, [](uint8_t* pixel) {
        const int opacity = pixel[3];
        if (opacity == 0 || opacity == 255)
        {
            return;
        }
        for (int i = 0; i < 3; ++i)
        {
            pixel[i] = static_cast<uint8_t>(std::max(0, 255 - ((255 - pixel[i]) * 255 + opacity / 2) / opacity));
        }
    });
}

} // namespace

// --- Reading the file ------------------------------------------------------------------------------------------------

uint64_t PsdReader::Number(int bytes)
{
    uint8_t data[8];
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, avio_read(m_input->Context(), data, bytes) != bytes);
    uint64_t number = 0;
    for (int i = 0; i < bytes; ++i)
    {
        number = number << 8 | data[i];
    }
    return number;
}

std::vector<uint8_t> PsdReader::ReadBlock(int64_t size)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size < 0 || size > kLargestResource);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                size > 0 && avio_read(m_input->Context(), data.data(), static_cast<int>(size)) != size);
    return data;
}

void PsdReader::Skip(int64_t size)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size < 0 || avio_seek(m_input->Context(), size, SEEK_CUR) < 0);
}

PsdReader::PsdReader(std::unique_ptr<InputStream> input) : m_input(std::move(input))
{
    AVIOContext* file = m_input->Context();
    avio_seek(file, 0, SEEK_SET);
    constexpr uint32_t kSignature = BlockName("8BPS");
    THROW_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, Number(4) != kSignature);
    const uint64_t version = Number(2);
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDVERSION, version != 1 && version != 2);
    m_isLarge = version == 2;
    Skip(6);
    m_channels = static_cast<int>(Number(2));
    const uint64_t height = Number(4);
    const uint64_t width = Number(4);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                av_image_check_size(static_cast<unsigned>(width), static_cast<unsigned>(height), 0, nullptr) < 0);
    m_width = static_cast<int>(width);
    m_height = static_cast<int>(height);
    m_depth = static_cast<int>(Number(2));
    m_mode = static_cast<Mode>(Number(2));
    const bool isKnownDepth = m_depth == 8 || m_depth == 16 ||
                              (m_depth == 32 && (m_mode == Mode::Rgb || m_mode == Mode::Grey)) ||
                              (m_depth == 1 && m_mode == Mode::Bitmap);
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, ColorChannels() == 0 || !isKnownDepth);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_channels < ColorChannels());

    m_palette = ReadBlock(static_cast<int64_t>(Number(4)));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_mode == Mode::Indexed && m_palette.size() < 768);
    // Each part begins where the one before ends, whatever is in that.
    const auto readPart = [&](int lengthSize, void (PsdReader::*read)(int64_t)) {
        const auto size = static_cast<int64_t>(Number(lengthSize));
        const int64_t position = avio_tell(file);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size < 0 || size > avio_size(file) - position);
        try
        {
            (this->*read)(size);
        }
        CATCH_LOG(); // the picture may be all right
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, avio_seek(file, position + size, SEEK_SET) < 0);
    };
    readPart(4, &PsdReader::ReadResources);
    readPart(m_isLarge ? 8 : 4, &PsdReader::ReadLayers);
    m_hasAlpha = m_hasAlpha && m_channels > ColorChannels() && m_mode != Mode::Bitmap && m_mode != Mode::Indexed;
    if ((m_mode == Mode::Rgb || m_mode == Mode::Indexed) && m_depth <= 16)
    {
        m_iccProfile = m_profile;
    }

    const uint64_t compression = Number(2);
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, compression > static_cast<uint64_t>(Compression::RunLength));
    m_compression = static_cast<Compression>(compression);
    m_pixels = avio_tell(file);
    if (m_compression == Compression::RunLength)
    {
        LocateRows();
    }
}

void PsdReader::ReadResources(int64_t size)
{
    AVIOContext* file = m_input->Context();
    const int64_t end = avio_tell(file) + size;
    constexpr int64_t kSmallest = 12;
    while (end - avio_tell(file) >= kSmallest)
    {
        Number(4); // most are called 8BIM
        const uint64_t id = Number(2);
        const auto nameLength = static_cast<int64_t>(Number(1));
        Skip(nameLength | 1); // together with its length, it has an even one
        const auto length = static_cast<int64_t>(Number(4));
        const int64_t next = avio_tell(file) + length + (length & 1);
        switch (id)
        {
        case kProfileResource:
            m_profile = ReadBlock(length);
            break;
        case kPreviewResource:
        {
            constexpr int64_t kHeaderSize = 28;
            Skip(kHeaderSize);
            m_preview = ReadBlock(length - kHeaderSize);
            break;
        }
        case kVersionResource:
            Number(4);
            m_hasPicture = Number(1) != 0;
            break;
        case kExifResource:
            m_exif = CleanExif(ReadBlock(length));
            break;
        default:
            break;
        }
        avio_seek(file, next, SEEK_SET);
    }
}

// Only finds out whether the first channel after the colours says how opaque the picture is.
void PsdReader::ReadLayers(int64_t size)
{
    AVIOContext* file = m_input->Context();
    const int64_t end = avio_tell(file) + size;
    const int lengthSize = m_isLarge ? 8 : 4;
    if (size < lengthSize + 2)
    {
        return;
    }
    if (Number(lengthSize) > 0)
    {
        m_hasAlpha = static_cast<int16_t>(Number(2)) < 0; // the number of layers
        return;
    }
    // With more than 8 bits, the layers are in one of the blocks at the end.
    Skip(static_cast<int64_t>(Number(4)));
    constexpr int64_t kSmallest = 12;
    while (!m_hasAlpha && end - avio_tell(file) >= kSmallest)
    {
        constexpr uint32_t kLongBlocks[] = {
            BlockName("LMsk"), BlockName("Lr16"), BlockName("Lr32"), BlockName("Layr"), BlockName("Mt16"),
            BlockName("Mt32"), BlockName("Mtrn"), BlockName("Alph"), BlockName("FMsk"), BlockName("lnk2"),
            BlockName("FEid"), BlockName("FXid"), BlockName("PxSD"),
        };
        Number(4); // 8BIM or 8B64
        const auto name = static_cast<uint32_t>(Number(4));
        const bool isLong = m_isLarge && std::ranges::find(kLongBlocks, name) != std::end(kLongBlocks);
        const auto length = static_cast<int64_t>(Number(isLong ? 8 : 4));
        const int64_t position = avio_tell(file);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length < 0 || length > end - position);
        switch (name)
        {
        case BlockName("Lr16"):
        case BlockName("Lr32"):
            m_hasAlpha = length >= 2 && static_cast<int16_t>(Number(2)) < 0;
            break;
        case BlockName("Mt16"):
        case BlockName("Mt32"):
        case BlockName("Mtrn"):
            m_hasAlpha = true;
            break;
        default:
            break;
        }
        avio_seek(file, position + (length + 3) / 4 * 4, SEEK_SET);
    }
}

// 0 for what we do not know.
int PsdReader::ColorChannels() const noexcept
{
    switch (m_mode)
    {
    case Mode::Bitmap:
    case Mode::Grey:
    case Mode::Indexed:
    case Mode::Duotone:
        return 1;
    case Mode::Rgb:
    case Mode::Lab:
        return 3;
    case Mode::Cmyk:
        return 4;
    default:
        return 0;
    }
}

int64_t PsdReader::RowSize() const noexcept
{
    return (int64_t{m_width} * m_depth + 7) / 8;
}

// The lengths of all rows come first.
void PsdReader::LocateRows()
{
    const int wanted = ColorChannels() + (m_hasAlpha ? 1 : 0);
    const int lengthSize = m_isLarge ? 4 : 2;
    const std::vector<uint8_t> lengths = ReadBlock(int64_t{1} * lengthSize * wanted * m_height);
    int64_t place = m_pixels + int64_t{1} * lengthSize * m_channels * m_height;
    m_rowPlaces.reserve(lengths.size() / lengthSize + 1);
    m_rowPlaces.push_back(place);
    for (size_t i = 0; i < lengths.size(); i += lengthSize)
    {
        for (int k = 0; k < lengthSize; ++k)
        {
            place += int64_t{lengths[i + k]} << 8 * (lengthSize - 1 - k);
        }
        m_rowPlaces.push_back(place);
    }
}

// Returns false when it is missing.
bool PsdReader::ReadRow(int channel, int y, std::span<uint8_t> row)
{
    AVIOContext* file = m_input->Context();
    const int64_t index = int64_t{1} * channel * m_height + y;
    const auto size = static_cast<int64_t>(row.size());
    if (m_compression == Compression::None)
    {
        return avio_seek(file, m_pixels + index * size, SEEK_SET) >= 0 &&
               avio_read(file, row.data(), static_cast<int>(size)) == size;
    }
    const int64_t begin = m_rowPlaces[static_cast<size_t>(index)];
    const int64_t end = m_rowPlaces[static_cast<size_t>(index) + 1];
    m_packed.resize(static_cast<size_t>(std::min(end - begin, 2 * size + 2))); // more than that is not needed
    if (avio_seek(file, begin, SEEK_SET) < 0 ||
        avio_read(file, m_packed.data(), static_cast<int>(m_packed.size())) != static_cast<int>(m_packed.size()))
    {
        return false;
    }
    Unpack(m_packed, row);
    return true;
}

// --- Decoding --------------------------------------------------------------------------------------------------------

// The colours as they are stored, one byte for each. The fourth byte is the opacity if it is not needed for them.
FramePtr PsdReader::ReadColors(int rows, int step)
{
    FramePtr frame = AllocateFrame();
    frame->format = m_hasAlpha ? AV_PIX_FMT_BGRA : AV_PIX_FMT_BGR0;
    frame->width = m_width;
    frame->height = rows;
    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    memset(frame->data[0], 255, size_t{1} * static_cast<size_t>(frame->linesize[0]) * rows); // white paper

    std::vector<uint8_t> row(static_cast<size_t>(RowSize()));
    for (int channel = 0; channel < ColorChannels(); ++channel)
    {
        const int place = m_mode == Mode::Rgb ? 2 - channel : channel;
        for (int y = 0; y < rows && ReadRow(channel, y * step, row); ++y)
        {
            uint8_t* target = frame->data[0] + ptrdiff_t{frame->linesize[0]} * y + place;
            for (int x = 0; x < m_width; ++x, target += 4)
            {
                switch (m_depth)
                {
                case 1:
                    *target = row[x / 8] >> (7 - x % 8) & 1 ? 0 : 255;
                    break;
                case 8:
                    *target = row[x];
                    break;
                default:
                    *target = static_cast<uint8_t>(((row[2 * x] << 8 | row[2 * x + 1]) * 255 + 32895) >> 16);
                    break;
                }
            }
        }
    }
    return frame;
}

std::vector<uint8_t> PsdReader::ReadOpacity(int rows, int step)
{
    std::vector<uint8_t> opacity(size_t{1} * m_width * rows, 255);
    std::vector<uint8_t> row(static_cast<size_t>(RowSize()));
    for (int y = 0; y < rows && ReadRow(ColorChannels(), y * step, row); ++y)
    {
        const int size = m_depth / 8;
        for (int x = 0; x < m_width; ++x)
        {
            opacity[size_t{1} * m_width * y + x] = row[size_t{1} * size * x]; // the highest byte says enough
        }
    }
    return opacity;
}

void PsdReader::ConvertColors(AVFrame& frame) const
{
    // Little CMS describes formats by numbers. The bytes in front of or behind the colours are skipped.
    constexpr uint32_t kGrey = COLORSPACE_SH(PT_GRAY) | CHANNELS_SH(1) | BYTES_SH(1) | EXTRA_SH(3);
    constexpr uint32_t kLab = COLORSPACE_SH(PT_Lab) | CHANNELS_SH(3) | BYTES_SH(1) | EXTRA_SH(1);
    switch (m_mode)
    {
    case Mode::Bitmap:
    case Mode::Grey:
    case Mode::Duotone:
        if (m_mode != Mode::Grey || !Convert(frame, OpenProfile(m_profile), kGrey))
        {
            ForEachPixel(frame, [](uint8_t* pixel) { pixel[1] = pixel[2] = pixel[0]; });
        }
        break;
    case Mode::Indexed:
        ForEachPixel(frame, [&](uint8_t* pixel) {
            const size_t index = pixel[0];
            pixel[0] = m_palette[512 + index];
            pixel[1] = m_palette[256 + index];
            pixel[2] = m_palette[index];
        });
        break;
    case Mode::Cmyk:
        if (!Convert(frame, OpenProfile(m_profile), TYPE_CMYK_8_REV) &&
            !Convert(frame, OpenProfile(ReadInkProfile()), TYPE_CMYK_8_REV))
        {
            ForEachPixel(frame, [](uint8_t* pixel) {
                const auto mix = [&](int ink) { return static_cast<uint8_t>(pixel[ink] * pixel[3] / 255); };
                const std::array<uint8_t, 3> color = {mix(2), mix(1), mix(0)};
                std::ranges::copy(color, pixel);
            });
        }
        break;
    case Mode::Lab:
        THROW_HR_IF(E_OUTOFMEMORY, !Convert(frame, ProfilePtr(cmsCreateLab4Profile(nullptr)), kLab));
        break;
    default:
        break;
    }
}

// Pictures with 32 bits per colour hold light.
FramePtr PsdReader::ReadLight(int rows, int step)
{
    FramePtr frame = AllocateFrame();
    frame->format = m_hasAlpha ? AV_PIX_FMT_GBRAPF32 : AV_PIX_FMT_GBRPF32;
    frame->width = m_width;
    frame->height = rows;
    ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    const auto placeOf = [&](int plane, int y) {
        return reinterpret_cast<float*>(frame->data[plane] + ptrdiff_t{frame->linesize[plane]} * y);
    };
    constexpr int kPlanes[] = {2, 0, 1, 3}; // green comes first
    const int planes = m_hasAlpha ? 4 : 3;
    std::vector<uint8_t> row(static_cast<size_t>(RowSize()));
    for (int i = 0; i < planes; ++i)
    {
        const int channel = i == 3 ? ColorChannels() : std::min(i, ColorChannels() - 1);
        for (int y = 0; y < rows; ++y)
        {
            float* target = placeOf(kPlanes[i], y);
            if (!ReadRow(channel, y * step, row))
            {
                std::fill_n(target, m_width, 1.0f);
                continue;
            }
            for (int x = 0; x < m_width; ++x)
            {
                uint32_t bits = 0;
                memcpy(&bits, row.data() + size_t{4} * x, sizeof(bits));
                target[x] = std::bit_cast<float>(_byteswap_ulong(bits));
            }
        }
    }
    for (int y = 0; m_hasAlpha && y < rows; ++y)
    {
        const float* opacity = placeOf(3, y);
        for (int plane = 0; plane < 3; ++plane)
        {
            float* color = placeOf(plane, y);
            for (int x = 0; x < m_width; ++x)
            {
                color[x] = opacity[x] > 0 ? 1 - (1 - color[x]) / opacity[x] : color[x]; // without the white paper
            }
        }
    }
    return frame;
}

Picture PsdReader::DecodePreview(int maxSize) const
{
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    THROW_HR_IF_NULL(WINCODEC_ERR_UNSUPPORTEDOPERATION, codec);
    const CodecContextPtr context(avcodec_alloc_context3(codec));
    THROW_IF_NULL_ALLOC(context.get());
    ThrowIfAvFailed(avcodec_open2(context.get(), codec, nullptr));
    const PacketPtr packet = AllocatePacket();
    ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(m_preview.size())));
    std::ranges::copy(m_preview, packet->data);
    ThrowIfAvFailed(avcodec_send_packet(context.get(), packet.get()));
    const FramePtr frame = AllocateFrame();
    ThrowIfAvFailed(avcodec_receive_frame(context.get(), frame.get()));
    return RenderPicture(*frame, {.maxSize = maxSize, .isStillImage = true});
}

Picture PsdReader::Decode(int maxSize)
{
    if (maxSize > 0 && !m_hasPicture && !m_preview.empty())
    {
        try
        {
            return DecodePreview(maxSize); // otherwise there is only a note that the picture is missing
        }
        CATCH_LOG();
    }
    // Three rows for one of a thumbnail are enough. These files are so large that it matters.
    const int step = maxSize > 0 ? std::max(1, std::max(m_width, m_height) / maxSize / 3) : 1;
    const int rows = (m_height + step - 1) / step;
    if (m_depth == 32)
    {
        return RenderLight(*ReadLight(rows, step), {.pixelAspect = {1, step}, .maxSize = maxSize});
    }
    const FramePtr frame = ReadColors(rows, step);
    ConvertColors(*frame);
    if (m_hasAlpha)
    {
        const std::vector<uint8_t> opacity = ReadOpacity(rows, step);
        auto next = opacity.begin();
        ForEachPixel(*frame, [&](uint8_t* pixel) { pixel[3] = *next++; });
        RemovePaper(*frame);
    }
    return RenderPicture(
        *frame,
        {.pixelAspect = {1, step}, .maxSize = maxSize, .isStillImage = true, .hasProfile = !m_iccProfile.empty()});
}

} // namespace lc
