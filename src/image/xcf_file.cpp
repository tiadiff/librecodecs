#include "pch.h"

#include "image/xcf_file.h"

#include <charconv>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <wincodec.h>
#include <zlib.h>

namespace lc
{
namespace
{

enum Property : uint32_t
{
    kEnd = 0,
    kPalette = 1,
    kFloating = 5,
    kOpacity = 6,
    kMode = 7,
    kVisible = 8,
    kUsesMask = 11,
    kOffsets = 15,
    kCompression = 17,
    kParasites = 21,
    kGroup = 29,
    kPath = 30,
    kExactOpacity = 33,
    kCompositeMode = 35,
    kCompositeSpace = 36,
    kBlendSpace = 37,
};

enum Compression : int
{
    kNone,
    kRunLengths,
    kZlib,
};

constexpr int kTile = 64; // The last ones in a row and in a column can be smaller.
constexpr size_t kMostLayers = 4096;
constexpr int kLongestSide = 1 << 18; // as in GIMP

int SizeOf(uint32_t number)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, number == 0 || number > static_cast<uint32_t>(kLongestSide));
    return static_cast<int>(number);
}

} // namespace

// Reads one thing after the other. Everything is big-endian. At the end of the file, it throws.
class XcfFile::Cursor
{
public:
    Cursor(std::span<const uint8_t> data, uint64_t place, bool isLarge) : m_data(data), m_isLarge(isLarge)
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, place > data.size());
        m_place = static_cast<size_t>(place);
    }

    std::span<const uint8_t> Bytes(size_t count)
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, count > m_data.size() - m_place);
        const auto bytes = m_data.subspan(m_place, count);
        m_place += count;
        return bytes;
    }

    uint32_t Number() { return AV_RB32(Bytes(4).data()); }
    int SignedNumber() { return static_cast<int>(Number()); }
    float Real() { return av_int2float(Number()); }
    uint64_t Pointer() { return m_isLarge ? AV_RB64(Bytes(8).data()) : Number(); }

    std::string_view Text()
    {
        const auto text = Bytes(Number());
        return {reinterpret_cast<const char*>(text.data()), text.empty() ? 0 : text.size() - 1}; // it ends with a zero
    }

    // A part that begins here.
    Cursor Part(size_t size) { return Cursor(Bytes(size), 0, m_isLarge); }
    bool IsAtEnd() const noexcept { return m_place == m_data.size(); }
    size_t Place() const noexcept { return m_place; }

private:
    std::span<const uint8_t> m_data;
    size_t m_place = 0;
    bool m_isLarge;
};

XcfFile::XcfFile(std::span<const uint8_t> data) : m_data(data)
{
    constexpr std::string_view kName = "gimp xcf ";
    constexpr int kFirstOfOthers = 100; // A program that was made of GIMP has other files with this name.
    constexpr int kFirstLarge = 11;
    Cursor beginning(data, 0, false);
    const auto name = beginning.Bytes(kName.size());
    THROW_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !std::ranges::equal(name, kName));
    const auto version = beginning.Bytes(5); // "file" or "v" and a number, and a zero
    if (version[0] == 'v')
    {
        const auto* digits = reinterpret_cast<const char*>(version.data()) + 1;
        std::from_chars(digits, digits + 3, m_version);
    }
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDVERSION, m_version >= kFirstOfOthers);

    Cursor cursor(data, beginning.Place(), m_version >= kFirstLarge);
    m_width = SizeOf(cursor.Number());
    m_height = SizeOf(cursor.Number());
    const uint32_t colors = cursor.Number();
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, colors > static_cast<uint32_t>(XcfColors::Palette));
    m_colors = static_cast<XcfColors>(colors);
    if (m_version >= 4)
    {
        ReadPrecision(cursor.Number());
    }
    ReadProperties(cursor);
    for (int i = 0; m_palette.size() < size_t{3} * 256; ++i) // The first version could not store any.
    {
        m_palette.insert(m_palette.end(), 3, static_cast<uint8_t>(i));
    }

    std::vector<Item> items;
    while (const uint64_t place = cursor.Pointer())
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, items.size() == kMostLayers);
        items.push_back(ReadLayer(place));
        if (items.back().path.empty())
        {
            items.back().path = {static_cast<uint32_t>(items.size())}; // older than groups
        }
    }
    std::erase_if(items, [](const Item& item) { return item.isFloating; });
    m_layers = Sort(items, {});
}

// The first version with this field had numbers that nobody else has, and two later ones had other numbers for halves.
void XcfFile::ReadPrecision(uint32_t number)
{
    struct Kind
    {
        uint32_t number;
        XcfPrecision precision;
    };
    constexpr Kind kFirst[] = {{0, {1}}, {1, {2}}, {2, {4, false, true}}, {3, {2, true, true}}, {4, {4, true, true}}};
    constexpr Kind kOlder[] = {{100, {1}}, {200, {2}}, {300, {4}}, {400, {2, true}}, {500, {4, true}}};
    constexpr Kind kKinds[] = {{100, {1}},       {200, {2}},       {300, {4}},
                               {500, {2, true}}, {600, {4, true}}, {700, {8, true}}};
    const auto kinds = m_version == 4  ? std::span<const Kind>(kFirst)
                       : m_version < 7 ? std::span<const Kind>(kOlder)
                                       : std::span<const Kind>(kKinds);
    const uint32_t base = m_version == 4 ? number : number / 100 * 100;
    const auto found = std::ranges::find(kinds, base, &Kind::number);
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, found == kinds.end());
    m_precision = found->precision;
    if (m_version > 4)
    {
        m_precision.isLinear = number == base; // The others have 50 or 75 more.
    }
}

// Those of the whole picture.
void XcfFile::ReadProperties(Cursor& cursor)
{
    for (uint32_t kind = cursor.Number();; kind = cursor.Number())
    {
        const uint32_t length = cursor.Number();
        if (kind == kEnd)
        {
            return;
        }
        if (kind == kPalette)
        {
            const uint32_t count = std::min(cursor.Number(), 256u); // The length is wrong in some files.
            const auto colors = cursor.Bytes(size_t{3} * count);
            m_palette.assign(colors.begin(), colors.end());
            m_palette.resize(size_t{3} * 256);
            continue;
        }
        Cursor content = cursor.Part(length);
        if (kind == kCompression)
        {
            m_compression = content.Bytes(1)[0];
        }
        else if (kind == kParasites)
        {
            ReadParasites(content);
        }
    }
}

// They have names. The profile is one of them.
void XcfFile::ReadParasites(Cursor cursor)
{
    while (!cursor.IsAtEnd())
    {
        const std::string_view name = cursor.Text();
        cursor.Number(); // for those who write such files
        const auto content = cursor.Bytes(cursor.Number());
        if (name == "icc-profile")
        {
            m_profile.assign(content.begin(), content.end());
        }
    }
}

XcfFile::Item XcfFile::ReadLayer(uint64_t place) const
{
    constexpr uint32_t kKinds = 6; // all colours without and with opacity
    Cursor cursor(m_data, place, m_version >= 11);
    Item item;
    XcfLayer& layer = item.layer;
    const int width = SizeOf(cursor.Number());
    const int height = SizeOf(cursor.Number());
    const uint32_t kind = cursor.Number();
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, kind >= kKinds);
    layer.hasOpacity = kind % 2 != 0;
    cursor.Text(); // its name
    ReadProperties(cursor, item);
    const uint64_t pixels = cursor.Pointer();
    const uint64_t mask = cursor.Pointer();
    if (item.isFloating || !layer.isVisible)
    {
        return item;
    }
    if (!layer.isGroup)
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, static_cast<XcfColors>(kind / 2) != m_colors);
        layer.pixels =
            FindPixels(pixels, width, height, (m_colors == XcfColors::Rgb ? 3 : 1) + (layer.hasOpacity ? 1 : 0));
    }
    if (mask != 0 && layer.mask)
    {
        Cursor channel(m_data, mask, m_version >= 11);
        const int maskWidth = SizeOf(channel.Number());
        const int maskHeight = SizeOf(channel.Number());
        channel.Text();
        Item unused;
        ReadProperties(channel, unused);
        layer.mask = FindPixels(channel.Pointer(), maskWidth, maskHeight, 1);
    }
    else
    {
        layer.mask.reset();
    }
    return item;
}

void XcfFile::ReadProperties(Cursor& cursor, Item& item) const
{
    XcfLayer& layer = item.layer;
    layer.mask.emplace(); // if there is one
    for (uint32_t kind = cursor.Number();; kind = cursor.Number())
    {
        Cursor content = cursor.Part(cursor.Number());
        switch (kind)
        {
        case kEnd:
            return;
        case kFloating:
            item.isFloating = true;
            break;
        case kOpacity:
            layer.opacity = static_cast<float>(std::min(content.Number(), 255u)) / 255;
            break;
        case kExactOpacity:
            layer.opacity = std::clamp(content.Real(), 0.0f, 1.0f);
            break;
        case kMode:
            layer.mode = content.SignedNumber();
            break;
        case kVisible:
            layer.isVisible = content.Number() != 0;
            break;
        case kUsesMask:
            if (content.Number() == 0)
            {
                layer.mask.reset();
            }
            break;
        case kOffsets:
            layer.left = std::clamp(content.SignedNumber(), -kLongestSide, kLongestSide);
            layer.top = std::clamp(content.SignedNumber(), -kLongestSide, kLongestSide);
            break;
        case kGroup:
            layer.isGroup = true;
            break;
        case kPath:
            item.path.clear();
            while (!content.IsAtEnd())
            {
                item.path.push_back(content.Number());
            }
            break;
        // Negative numbers say that nobody has chosen them.
        case kCompositeMode:
            layer.compositeMode = std::abs(content.SignedNumber());
            break;
        case kCompositeSpace:
            layer.compositeSpace = std::abs(content.SignedNumber());
            break;
        case kBlendSpace:
            layer.blendSpace = std::abs(content.SignedNumber());
            break;
        default:
            break;
        }
    }
}

XcfPixels XcfFile::FindPixels(uint64_t place, int width, int height, int channels) const
{
    const bool isLarge = m_version >= 11;
    Cursor cursor(m_data, place, isLarge);
    const bool isSame = SizeOf(cursor.Number()) == width && SizeOf(cursor.Number()) == height;
    XcfPixels pixels{.width = width, .height = height, .bytes = channels * m_precision.bytes};
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isSame || cursor.SignedNumber() != pixels.bytes);
    // There was a plan to store smaller versions as well. Only the first level has something in it.
    Cursor level(m_data, cursor.Pointer(), isLarge);
    level.Bytes(8); // the size once more
    const size_t count = size_t{1} * ((width + kTile - 1) / kTile) * ((height + kTile - 1) / kTile);
    for (size_t i = 0; i < count; ++i)
    {
        pixels.tiles.push_back(level.Pointer());
    }
    return pixels;
}

// Puts the layers of a group together, or those outside of all groups. In the file, the uppermost comes first.
std::vector<XcfLayer> XcfFile::Sort(std::vector<Item>& items, const std::vector<uint32_t>& group)
{
    std::vector<Item*> members;
    for (Item& item : items)
    {
        if (item.path.size() == group.size() + 1 && std::equal(group.begin(), group.end(), item.path.begin()))
        {
            members.push_back(&item);
        }
    }
    std::ranges::stable_sort(members, std::ranges::greater(), [](const Item* item) { return item->path.back(); });
    std::vector<XcfLayer> layers;
    for (Item* const item : members)
    {
        layers.push_back(std::move(item->layer));
        if (layers.back().isGroup)
        {
            layers.back().members = Sort(items, item->path);
        }
    }
    return layers;
}

std::vector<uint8_t> XcfFile::Read(const XcfPixels& pixels, const RECT& part) const
{
    const auto bytes = static_cast<size_t>(pixels.bytes);
    const auto width = static_cast<size_t>(part.right - part.left);
    std::vector<uint8_t> result(width * static_cast<size_t>(part.bottom - part.top) * bytes);
    for (int row = part.top / kTile; row * kTile < part.bottom; ++row)
    {
        for (int column = part.left / kTile; column * kTile < part.right; ++column)
        {
            const std::vector<uint8_t> tile = ReadTile(pixels, column, row);
            const int tileWidth = std::min(kTile, pixels.width - column * kTile);
            const int left = std::max<int>(part.left, column * kTile);
            const int right = std::min<int>(part.right, column * kTile + tileWidth);
            const int bottom = std::min<int>(part.bottom, (row + 1) * kTile);
            for (int y = std::max<int>(part.top, row * kTile); y < bottom; ++y)
            {
                const size_t source = size_t{1} * (y - row * kTile) * tileWidth + (left - column * kTile);
                const size_t target = width * static_cast<size_t>(y - part.top) + static_cast<size_t>(left - part.left);
                memcpy(result.data() + target * bytes, tile.data() + source * bytes,
                       static_cast<size_t>(right - left) * bytes);
            }
        }
    }
    return result;
}

std::vector<uint8_t> XcfFile::ReadTile(const XcfPixels& pixels, int column, int row) const
{
    const size_t count =
        size_t{1} * std::min(kTile, pixels.width - column * kTile) * std::min(kTile, pixels.height - row * kTile);
    const auto bytes = static_cast<size_t>(pixels.bytes);
    std::vector<uint8_t> tile(count * bytes);
    const uint64_t begin = pixels.tiles[size_t{1} * row * ((pixels.width + kTile - 1) / kTile) + column];
    if (begin == 0 || begin >= m_data.size())
    {
        return tile;
    }
    auto place = static_cast<size_t>(begin);
    if (m_compression == kZlib)
    {
        auto length = static_cast<uLongf>(tile.size());
        const size_t rest = std::min<size_t>(m_data.size() - place, UINT32_MAX);
        uncompress(tile.data(), &length, m_data.data() + place, static_cast<uLong>(rest));
        return tile;
    }
    if (m_compression == kNone)
    {
        std::ranges::copy(m_data.subspan(place, std::min(tile.size(), m_data.size() - place)), tile.begin());
        return tile;
    }
    // The first byte of every pixel, then the second one, and so on.
    const auto next = [&] { return place < m_data.size() ? m_data[place++] : uint8_t{0}; };
    for (size_t byte = 0; byte < bytes; ++byte)
    {
        for (size_t i = 0; i < count && place < m_data.size();)
        {
            constexpr uint8_t kLongRun = 127;
            constexpr uint8_t kLongPiece = 128;
            const uint8_t code = next();
            const bool isRun = code <= kLongRun;
            size_t length = isRun ? size_t{code} + 1 : size_t{256} - code;
            if (code == kLongRun || code == kLongPiece)
            {
                length = size_t{next()} << 8;
                length |= next();
            }
            const uint8_t repeated = isRun ? next() : uint8_t{0};
            for (size_t k = 0; k < length && i < count; ++k, ++i)
            {
                tile[i * bytes + byte] = isRun ? repeated : next();
            }
        }
    }
    return tile;
}

} // namespace lc
