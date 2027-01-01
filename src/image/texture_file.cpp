#include "pch.h"

#include "image/texture_file.h"
#include "image/collage.h"
#include "image/dds_reader.h"
#include "office/bytes.h"

#include <algorithm>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/lzo.h>
}
#include <shlwapi.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

std::string_view ToText(Bytes data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

// How graphics cards want the pixels. Everybody uses the same few ways, so what is in these files becomes a DDS file,
// which is read by others.
struct Pixels
{
    int bits = 0;                    // of a pixel
    uint32_t letters = 0;            // of the ways that work with blocks of 16 pixels, such as "DXT1"
    std::array<uint32_t, 4> masks{}; // or which bits are red, green, blue and the opacity
    bool isGrey = false;

    size_t SizeOf(int width, int height) const noexcept
    {
        constexpr int kBlock = 4;
        const auto round = [&](int length) {
            return static_cast<size_t>(letters != 0 ? (length + kBlock - 1) / kBlock * kBlock : length);
        };
        return round(width) * round(height) * static_cast<size_t>(bits) / 8;
    }
};

constexpr Pixels kDxt1 = {.bits = 4, .letters = MKTAG('D', 'X', 'T', '1')};
constexpr Pixels kDxt3 = {.bits = 8, .letters = MKTAG('D', 'X', 'T', '3')};
constexpr Pixels kDxt5 = {.bits = 8, .letters = MKTAG('D', 'X', 'T', '5')};

std::unique_ptr<PictureReader> Open(const Pixels& pixels, int width, int height, Bytes data)
{
    constexpr int kLongest = 16'384;
    constexpr size_t kHead = 128;
    Require(width > 0 && height > 0 && width <= kLongest && height <= kLongest && pixels.bits > 0);
    data = data.first(std::min(data.size(), pixels.SizeOf(width, height)));
    std::vector<uint8_t> file(kHead + data.size());
    const auto store = [&](size_t place, uint32_t number) { memcpy(&file[place], &number, sizeof(number)); };
    store(0, MKTAG('D', 'D', 'S', ' '));
    store(4, 124);
    store(8, 0x1007); // what is known: the width, the height and the kind of the pixels
    store(12, static_cast<uint32_t>(height));
    store(16, static_cast<uint32_t>(width));
    store(76, 32);
    const uint32_t opacity = pixels.masks[3] != 0 ? 1u : 0u;
    store(80, pixels.letters != 0 ? 4u : (pixels.isGrey ? 0x20000u : 0x40u) | opacity);
    store(84, pixels.letters);
    store(88, pixels.letters != 0 ? 0u : static_cast<uint32_t>(pixels.bits));
    for (size_t i = 0; i < pixels.masks.size(); ++i)
    {
        store(92 + 4 * i, pixels.masks[i]);
    }
    store(108, 0x1000);
    std::ranges::copy(data, file.begin() + kHead);
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(file.data(), static_cast<UINT>(file.size())));
    THROW_IF_NULL_ALLOC(stream);
    return std::make_unique<DdsReader>(InputStream::Create(stream.get()));
}

// --- Valve ----------------------------------------------------------------------------------------------------------

Pixels PixelsOfValve(uint32_t number) noexcept
{
    switch (number)
    {
    case 0:
        return {.bits = 32, .masks = {0xff, 0xff00, 0xff0000, 0xff000000}};
    case 1:
        return {.bits = 32, .masks = {0xff000000, 0xff0000, 0xff00, 0xff}};
    case 2:
    case 9:
        return {.bits = 24, .masks = {0xff, 0xff00, 0xff0000, 0}};
    case 3:
    case 10:
        return {.bits = 24, .masks = {0xff0000, 0xff00, 0xff, 0}};
    case 4:
        return {.bits = 16, .masks = {0x1f, 0x7e0, 0xf800, 0}};
    case 5:
    case 8:
        return {.bits = 8, .masks = {0xff, 0, 0, 0}, .isGrey = true};
    case 6:
        return {.bits = 16, .masks = {0xff, 0, 0, 0xff00}, .isGrey = true};
    case 11:
        return {.bits = 32, .masks = {0xff00, 0xff0000, 0xff000000, 0xff}};
    case 12:
        return {.bits = 32, .masks = {0xff0000, 0xff00, 0xff, 0xff000000}};
    case 13:
    case 20:
        return kDxt1;
    case 14:
        return kDxt3;
    case 15:
        return kDxt5;
    case 16:
        return {.bits = 32, .masks = {0xff0000, 0xff00, 0xff, 0}};
    case 17:
        return {.bits = 16, .masks = {0xf800, 0x7e0, 0x1f, 0}};
    case 18:
        return {.bits = 16, .masks = {0x7c00, 0x3e0, 0x1f, 0}};
    case 19:
        return {.bits = 16, .masks = {0xf00, 0xf0, 0xf, 0xf000}};
    case 21:
        return {.bits = 16, .masks = {0x7c00, 0x3e0, 0x1f, 0x8000}};
    case 24:
        return {.bits = 64, .letters = 113}; // numbers with a point
    default:
        return {};
    }
}

std::unique_ptr<PictureReader> OpenValve(Bytes file)
{
    constexpr uint32_t kIsCube = 0x4000;
    const auto minor = At<uint32_t>(file, 8);
    const int width = At<uint16_t>(file, 16);
    const int height = At<uint16_t>(file, 18);
    const auto flags = At<uint32_t>(file, 20);
    const auto frames = std::max<size_t>(At<uint16_t>(file, 24), 1);
    const Pixels pixels = PixelsOfValve(At<uint32_t>(file, 52));
    const size_t depth = minor >= 2 ? std::max<size_t>(At<uint16_t>(file, 63), 1) : 1;
    // The largest one comes last. For something that moves, all its pictures are there.
    const size_t size = pixels.letters == 113 ? size_t{8} * static_cast<size_t>(width) * static_cast<size_t>(height)
                                              : pixels.SizeOf(width, height);
    size_t faces = 1;
    if ((flags & kIsCube) != 0)
    {
        const bool hasBall = minor < 5 && At<uint16_t>(file, 26) != 0xffff; // Older ones have a seventh picture.
        faces = hasBall ? 7 : 6;
    }
    const size_t all = size * frames * faces * depth;
    Require(size > 0 && all <= file.size());
    return Open(pixels, width, height, file.subspan(file.size() - all, size));
}

// --- Blizzard -------------------------------------------------------------------------------------------------------

// Every pixel is a number of a colour, and behind all of them, there is the opacity with 0, 1, 4 or 8 bits.
std::unique_ptr<PictureReader> OpenWithPalette(Bytes palette, Bytes data, int width, int height, uint32_t depth)
{
    constexpr int kLongest = 8192;
    Require(width > 0 && height > 0 && width <= kLongest && height <= kLongest);
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    Require(data.size() >= count && palette.size() >= 1024);
    Picture picture{.width = width, .height = height, .hasAlpha = depth > 0};
    picture.pixels.resize(4 * count);
    for (size_t i = 0; i < count; ++i)
    {
        std::copy_n(&palette[size_t{4} * data[i]], 3, &picture.pixels[4 * i]);
        const size_t bit = i * depth;
        const uint32_t byte = depth > 0 && count + bit / 8 < data.size() ? data[count + bit / 8] : 255;
        const uint32_t most = depth == 8 ? 255 : depth == 4 ? 15 : 1;
        picture.pixels[4 * i + 3] = static_cast<uint8_t>((byte >> bit % 8 & most) * 255 / most);
    }
    auto collage = std::make_unique<Collage>(width, height);
    collage->Add(picture);
    return collage;
}

// Its colours are not converted, and the fourth one is the opacity. Nobody else has such JPEG files.
std::unique_ptr<PictureReader> OpenStrangeJpeg(const std::vector<uint8_t>& jpeg)
{
    const AVCodec* const codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    THROW_HR_IF_NULL(E_NOTIMPL, codec);
    const CodecContextPtr context(avcodec_alloc_context3(codec));
    const PacketPtr packet(av_packet_alloc());
    const FramePtr frame(av_frame_alloc());
    THROW_IF_NULL_ALLOC(context);
    THROW_IF_NULL_ALLOC(packet);
    THROW_IF_NULL_ALLOC(frame);
    ThrowIfAvFailed(avcodec_open2(context.get(), codec, nullptr));
    ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(jpeg.size())));
    std::ranges::copy(jpeg, packet->data);
    ThrowIfAvFailed(avcodec_send_packet(context.get(), packet.get()));
    ThrowIfAvFailed(avcodec_receive_frame(context.get(), frame.get()));
    Require(frame->data[0] && frame->data[1] && frame->data[2]);
    Picture picture{.width = frame->width, .height = frame->height};
    picture.pixels.resize(size_t{4} * static_cast<size_t>(picture.width) * static_cast<size_t>(picture.height), 255);
    const bool hasNames = frame->format == AV_PIX_FMT_GBRP || frame->format == AV_PIX_FMT_GBRAP;
    Require(hasNames || frame->format == AV_PIX_FMT_YUVJ444P || frame->format == AV_PIX_FMT_YUV444P ||
            frame->format == AV_PIX_FMT_YUVA444P);
    // FFmpeg stores green, blue and red in this order if it takes them for colours.
    const std::array<int, 3> planes = hasNames ? std::array{2, 0, 1} : std::array{0, 1, 2};
    for (int y = 0; y < picture.height; ++y)
    {
        uint8_t* const row = &picture.pixels[size_t{4} * static_cast<size_t>(picture.width) * y];
        for (size_t channel = 0; channel < planes.size(); ++channel)
        {
            const auto plane = static_cast<size_t>(planes[channel]);
            const uint8_t* const source = frame->data[plane] + ptrdiff_t{frame->linesize[plane]} * y;
            for (int x = 0; x < picture.width; ++x)
            {
                row[size_t{4} * x + channel] = source[x];
            }
        }
    }
    auto collage = std::make_unique<Collage>(picture.width, picture.height);
    collage->Add(picture);
    return collage;
}

std::unique_ptr<PictureReader> OpenBlizzard(Bytes file)
{
    constexpr size_t kPalette = 1024;
    const bool isOld = file[3] == '1';
    const int width = At<int>(file, 12);
    const int height = At<int>(file, 16);
    const size_t lists = isOld ? 28 : 20;
    const auto begin = At<uint32_t>(file, lists);
    const auto length = At<uint32_t>(file, lists + 64);
    const size_t behind = lists + 128;
    Require(begin <= file.size() && length <= file.size() - begin && behind <= file.size());
    const Bytes data = file.subspan(begin, length);
    if (isOld)
    {
        const auto kind = At<uint32_t>(file, 4);
        const auto depth = At<uint32_t>(file, 8);
        if (kind == 0)
        {
            // The first part of the JPEG file is the same for all sizes.
            const auto shared = At<uint32_t>(file, behind);
            Require(shared <= file.size() - behind - 4);
            std::vector<uint8_t> jpeg(file.begin() + static_cast<ptrdiff_t>(behind + 4),
                                      file.begin() + static_cast<ptrdiff_t>(behind + 4 + shared));
            jpeg.insert(jpeg.end(), data.begin(), data.end());
            return OpenStrangeJpeg(jpeg);
        }
        return OpenWithPalette(file.subspan(behind), data, width, height, depth);
    }
    const uint8_t way = file[8];
    const uint8_t depth = file[9];
    const uint8_t opacity = file[10];
    if (way == 1)
    {
        Require(behind + kPalette <= file.size());
        return OpenWithPalette(file.subspan(behind, kPalette), data, width, height, depth);
    }
    if (way == 2)
    {
        return Open(depth <= 1 ? kDxt1 : opacity == 7 ? kDxt5 : kDxt3, width, height, data);
    }
    return Open({.bits = 32, .masks = {0xff0000, 0xff00, 0xff, 0xff000000}}, width, height, data);
}

// --- Bohemia --------------------------------------------------------------------------------------------------------

Pixels PixelsOfBohemia(uint16_t number) noexcept
{
    switch (number)
    {
    case 0xff01:
        return kDxt1;
    case 0xff03:
        return kDxt3;
    case 0xff05:
        return kDxt5;
    case 0x4444:
        return {.bits = 16, .masks = {0xf00, 0xf0, 0xf, 0xf000}};
    case 0x1555:
        return {.bits = 16, .masks = {0x7c00, 0x3e0, 0x1f, 0x8000}};
    case 0x8888:
        return {.bits = 32, .masks = {0xff0000, 0xff00, 0xff, 0xff000000}};
    case 0x8080:
        return {.bits = 16, .masks = {0xff, 0, 0, 0xff00}, .isGrey = true};
    default:
        return {};
    }
}

std::unique_ptr<PictureReader> OpenBohemia(Bytes file)
{
    const Pixels pixels = PixelsOfBohemia(At<uint16_t>(file, 0));
    size_t place = 2;
    while (ToText(file.subspan(std::min(place, file.size()))).starts_with("GGAT"sv)) // what it is about
    {
        place += size_t{12} + At<uint32_t>(file, place + 8);
    }
    place += size_t{2} + size_t{3} * At<uint16_t>(file, place); // a palette
    constexpr int kIsPacked = 0x8000;
    const int first = At<uint16_t>(file, place);
    const int width = first & ~kIsPacked;
    const int height = At<uint16_t>(file, place + 2);
    const size_t length = At<uint32_t>(file, place + 3) >> 8;
    place += 7;
    Require(place <= file.size() && pixels.bits > 0 && width > 0 && height > 0);
    const Bytes data = file.subspan(place, std::min(length, file.size() - place));
    const size_t size = pixels.SizeOf(width, height);
    const bool isPacked = (first & kIsPacked) != 0 || (pixels.letters == 0 && length < size);
    if (!isPacked)
    {
        return Open(pixels, width, height, data);
    }
    std::vector<uint8_t> packed(data.begin(), data.end());
    packed.resize(packed.size() + AV_LZO_INPUT_PADDING);
    std::vector<uint8_t> unpacked(size + AV_LZO_OUTPUT_PADDING);
    int left = static_cast<int>(size);
    int more = static_cast<int>(data.size());
    av_lzo1x_decode(unpacked.data(), &left, packed.data(), &more);
    Require(left == 0);
    return Open(pixels, width, height, Bytes(unpacked).first(size));
}

struct Kind
{
    std::string_view beginning;
    std::unique_ptr<PictureReader> (*open)(Bytes file);
};
constexpr Kind kKinds[] = {
    {"VTF\0\7\0\0\0"sv, OpenValve},  {"BLP1"sv, OpenBlizzard},        {"BLP2\1\0\0\0"sv, OpenBlizzard},
    {"\x01\xffGGAT"sv, OpenBohemia}, {"\x03\xffGGAT"sv, OpenBohemia}, {"\x05\xffGGAT"sv, OpenBohemia},
    {"\x44\x44GGAT"sv, OpenBohemia}, {"\x55\x15GGAT"sv, OpenBohemia}, {"\x88\x88GGAT"sv, OpenBohemia},
    {"\x80\x80GGAT"sv, OpenBohemia},
};

const Kind* FindKind(Bytes beginning) noexcept
{
    const auto found =
        std::ranges::find_if(kKinds, [&](const Kind& kind) { return ToText(beginning).starts_with(kind.beginning); });
    return found != std::end(kKinds) ? found : nullptr;
}

} // namespace

bool IsGameTexture(Bytes beginning) noexcept
{
    return FindKind(beginning) != nullptr;
}

std::unique_ptr<PictureReader> OpenGameTexture(const std::vector<uint8_t>& file)
{
    const Kind* const kind = FindKind(file);
    THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, kind);
    return kind->open(file);
}

} // namespace lc
