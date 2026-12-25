#include "pch.h"

#include "subtitles/disc_pictures.h"

#include <cmath>

extern "C"
{
#include <libavutil/intreadwrite.h>
}

namespace lc
{
namespace
{

// A picture consists of parts, each with its kind, its size and its content. The first says what is seen, and the last
// one is empty.
enum class Part : uint8_t
{
    Palette = 0x14,
    Object = 0x15,
    Composition = 0x16,
    Window = 0x17,
    End = 0x80,
};
constexpr size_t kPartHeaderSize = 3;

// Calls a function with the kind and the content of every part, until it returns false. Whether all of them were
// complete.
template <typename Function>
bool ForEachPart(std::span<uint8_t> data, Function function)
{
    while (data.size() >= kPartHeaderSize)
    {
        const size_t size = kPartHeaderSize + AV_RB16(data.data() + 1);
        if (size > data.size())
        {
            return false;
        }
        if (!function(static_cast<Part>(data[0]), data.subspan(kPartHeaderSize, size - kPartHeaderSize)))
        {
            return true;
        }
        data = data.subspan(size);
    }
    return data.empty();
}

bool IsComplete(std::span<uint8_t> data)
{
    bool isComplete = false;
    ForEachPart(data, [&](Part part, std::span<uint8_t>) {
        isComplete = part == Part::End;
        return !isComplete;
    });
    return isComplete;
}

// Whether there is nothing to be seen, nor something that a later picture needs.
bool IsEmpty(std::span<uint8_t> data)
{
    constexpr size_t kObjectCount = 10; // where it is in the composition
    bool isEmpty = true;
    ForEachPart(data, [&](Part part, std::span<uint8_t> content) {
        const bool showsSomething =
            part == Part::Composition && content.size() > kObjectCount && content[kObjectCount] != 0;
        isEmpty = isEmpty && !showsSomething && part != Part::Palette && part != Part::Object;
        return true;
    });
    return isEmpty;
}

// --- Colours --------------------------------------------------------------------------------------------------------

struct Matrix
{
    double red;
    double blue;
};
constexpr Matrix kForSd{0.299, 0.114};   // BT.601
constexpr Matrix kForHd{0.2126, 0.0722}; // BT.709

using Rgb = std::array<double, 3>; // from 0 to 1

uint8_t ToByte(double value) noexcept
{
    return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0, 255.0)));
}

// In a palette, a colour is its luma, the difference to red and the one to blue.
Rgb ReadColor(const uint8_t* color, const Matrix& matrix) noexcept
{
    const double luma = (color[0] - 16) / 219.0;
    const double red = luma + 2 * (1 - matrix.red) * (color[1] - 128) / 224.0;
    const double blue = luma + 2 * (1 - matrix.blue) * (color[2] - 128) / 224.0;
    const double green = (luma - matrix.red * red - matrix.blue * blue) / (1 - matrix.red - matrix.blue);
    return {std::clamp(red, 0.0, 1.0), std::clamp(green, 0.0, 1.0), std::clamp(blue, 0.0, 1.0)};
}

// Windows takes the red of these pictures for blue and the blue for red. It also expects the matrix for SD in all of
// them. So they get colours that are right afterwards.
void WriteColorForWindows(uint8_t* color, const Rgb& rgb) noexcept
{
    const auto [blue, green, red] = rgb;
    const double luma = kForSd.red * red + (1 - kForSd.red - kForSd.blue) * green + kForSd.blue * blue;
    color[0] = ToByte(16 + 219 * luma);
    color[1] = ToByte(128 + 112 * (red - luma) / (1 - kForSd.red));
    color[2] = ToByte(128 + 112 * (blue - luma) / (1 - kForSd.blue));
}

void RepairColors(std::span<uint8_t> data)
{
    const Matrix* matrix = &kForHd;
    ForEachPart(data, [&](Part part, std::span<uint8_t> content) {
        if (part == Part::Composition && content.size() >= 4)
        {
            constexpr int kSdHeight = 576;
            matrix = AV_RB16(content.data() + 2) > kSdHeight ? &kForHd : &kForSd;
        }
        if (part == Part::Palette && content.size() >= 2)
        {
            constexpr size_t kEntrySize = 5; // the number of the colour, the colour and its opacity
            for (content = content.subspan(2); content.size() >= kEntrySize; content = content.subspan(kEntrySize))
            {
                uint8_t* color = content.data() + 1;
                const bool isGrey = color[1] == 128 && color[2] == 128;
                if (!isGrey)
                {
                    WriteColorForWindows(color, ReadColor(color, *matrix));
                }
            }
        }
        return true;
    });
}

// --- Writing --------------------------------------------------------------------------------------------------------

class Writer
{
public:
    std::vector<uint8_t> data;

    void Byte(uint8_t value) { data.push_back(value); }
    void Number(size_t value, int bytes = 2)
    {
        for (int i = bytes - 1; i >= 0; --i)
        {
            Byte(static_cast<uint8_t>(value >> 8 * i));
        }
    }
    void Add(Part part, std::span<const uint8_t> content)
    {
        Byte(static_cast<uint8_t>(part));
        Number(content.size());
        data.insert(data.end(), content.begin(), content.end());
    }
};

// Pixels that follow each other in a row and have the same colour. A 0 announces everything but single pixels.
void WriteRun(Writer& writer, uint8_t color, size_t length)
{
    constexpr size_t kLongestShort = 63;
    constexpr uint8_t kLong = 0x40;
    constexpr uint8_t kColored = 0x80;
    if (color != 0 && length <= 3)
    {
        writer.data.insert(writer.data.end(), length, color);
        return;
    }
    const uint8_t kind = color != 0 ? kColored : 0;
    writer.Byte(0);
    if (length <= kLongestShort)
    {
        writer.Byte(static_cast<uint8_t>(kind | length));
    }
    else
    {
        writer.Byte(static_cast<uint8_t>(kind | kLong | length >> 8));
        writer.Byte(static_cast<uint8_t>(length));
    }
    if (color != 0)
    {
        writer.Byte(color);
    }
}

std::vector<uint8_t> WritePixels(const Overlay& overlay)
{
    Writer writer;
    const auto width = static_cast<size_t>(overlay.size.cx);
    for (std::span<const uint8_t> rest = overlay.pixels; !rest.empty(); rest = rest.subspan(width))
    {
        const std::span<const uint8_t> row = rest.first(width);
        for (size_t start = 0; start < width;)
        {
            const auto end = std::ranges::find_if(row.subspan(start), [&](uint8_t each) { return each != row[start]; });
            const auto length = static_cast<size_t>(end - row.subspan(start).begin());
            WriteRun(writer, row[start], length);
            start += length;
        }
        writer.Number(0); // the end of the row
    }
    return std::move(writer.data);
}

} // namespace

std::vector<PacketPtr> DiscPictures::Convert(const AVPacket& packet)
{
    const std::span<const uint8_t> data(packet.data, static_cast<size_t>(packet.size));
    if (m_unfinished)
    {
        const int size = m_unfinished->size;
        ThrowIfAvFailed(av_grow_packet(m_unfinished.get(), packet.size));
        std::ranges::copy(data, m_unfinished->data + size);
    }
    else
    {
        m_unfinished = WithContent(packet, data);
    }
    constexpr int kLimit = 16 << 20; // far more than a picture needs
    if (m_unfinished->size > kLimit)
    {
        m_unfinished.reset();
        return {};
    }
    const std::span<uint8_t> picture(m_unfinished->data, static_cast<size_t>(m_unfinished->size));
    std::vector<PacketPtr> pictures;
    if (IsComplete(picture))
    {
        RepairColors(picture);
        PacketPtr finished = std::move(m_unfinished);
        pictures.push_back(IsEmpty(picture) ? WithContent(*finished, std::string_view()) : std::move(finished));
    }
    return pictures;
}

std::vector<uint8_t> WriteDiscPicture(const Overlay& overlay, uint16_t number)
{
    constexpr uint8_t kFrameRate = 0x10; // the only value that is allowed
    constexpr uint8_t kNewScene = 0x80;  // it does not need anything from the ones before
    Writer composition;
    composition.Number(overlay.screen.cx);
    composition.Number(overlay.screen.cy);
    composition.Byte(kFrameRate);
    composition.Number(number);
    composition.Byte(kNewScene);
    composition.Number(0);    // the palette is complete, and has the number 0
    composition.Byte(1);      // objects
    composition.Number(0, 4); // the numbers of the object and its window, and nothing special
    composition.Number(overlay.place.x);
    composition.Number(overlay.place.y);

    Writer window;
    window.Number(0x0100); // there is one, with the number 0
    window.Number(overlay.place.x);
    window.Number(overlay.place.y);
    window.Number(overlay.size.cx);
    window.Number(overlay.size.cy);

    Writer palette;
    palette.Number(0); // its number and version
    for (size_t i = 0; i < overlay.colors.size(); ++i)
    {
        const uint32_t color = overlay.colors[i];
        const Rgb rgb{(color >> 16 & 0xff) / 255.0, (color >> 8 & 0xff) / 255.0, (color & 0xff) / 255.0};
        std::array<uint8_t, 3> written{};
        WriteColorForWindows(written.data(), rgb);
        palette.Byte(static_cast<uint8_t>(i + 1));
        palette.data.insert(palette.data.end(), written.begin(), written.end());
        palette.Byte(static_cast<uint8_t>(color >> 24));
    }

    Writer picture;
    picture.Add(Part::Composition, composition.data);
    picture.Add(Part::Window, window.data);
    picture.Add(Part::Palette, palette.data);

    // The size of a part has 16 bits, so large objects are cut into several.
    constexpr size_t kLargest = 65'000;
    constexpr uint8_t kFirst = 0x80;
    constexpr uint8_t kLast = 0x40;
    const std::vector<uint8_t> pixels = WritePixels(overlay);
    for (size_t start = 0; start < pixels.size(); start += kLargest)
    {
        const bool isFirst = start == 0;
        const size_t size = std::min(kLargest, pixels.size() - start);
        const bool isLast = start + size == pixels.size();
        Writer object;
        object.Number(0, 3); // its number and version
        object.Byte((isFirst ? kFirst : 0) | (isLast ? kLast : 0));
        if (isFirst)
        {
            object.Number(4 + pixels.size(), 3); // with its own size, which follows
            object.Number(overlay.size.cx);
            object.Number(overlay.size.cy);
        }
        object.data.insert(object.data.end(), pixels.begin() + start, pixels.begin() + start + size);
        picture.Add(Part::Object, object.data);
    }
    picture.Add(Part::End, {});
    return std::move(picture.data);
}

} // namespace lc
