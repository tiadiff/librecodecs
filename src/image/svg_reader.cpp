#include "pch.h"

#include "image/svg_reader.h"

#include <cmath>
#include <map>
#include <mutex>

#include <lunasvg/lunasvg.h>
#include <wincodec.h>
#include <zlib.h>

namespace lc
{
namespace
{

constexpr size_t kLongestText = 128 * 1024 * 1024;

// The abbreviations that a text defines before it begins. Those of Adobe Illustrator are full of them, and the library
// does not know any.
std::map<std::string_view, std::string_view> ReadAbbreviations(std::string_view definitions)
{
    constexpr std::string_view kBegin = "<!ENTITY";
    constexpr std::string_view kSpace = " \t\r\n";
    std::map<std::string_view, std::string_view> abbreviations;
    for (size_t place = definitions.find(kBegin); place != definitions.npos; place = definitions.find(kBegin, place))
    {
        const size_t name = definitions.find_first_not_of(kSpace, place + kBegin.size());
        const size_t end = definitions.find_first_of(kSpace, name);
        const size_t quote = definitions.find_first_not_of(kSpace, end);
        if (quote == definitions.npos)
        {
            break;
        }
        place = quote + 1;
        const size_t last = definitions.find(definitions[quote], quote + 1);
        if ((definitions[quote] == '"' || definitions[quote] == '\'') && last != definitions.npos)
        {
            abbreviations.emplace(definitions.substr(name, end - name),
                                  definitions.substr(quote + 1, last - quote - 1));
            place = last;
        }
    }
    return abbreviations;
}

// Writes out what the abbreviations stand for.
std::string WriteOut(const std::string& text)
{
    const size_t type = text.find("<!DOCTYPE");
    const size_t begin = text.find_first_of("[>", type);
    if (type == text.npos || begin == text.npos || text[begin] == '>')
    {
        return text;
    }
    const size_t end = text.find("]>", begin);
    const auto abbreviations = ReadAbbreviations(std::string_view(text).substr(begin, end - begin));
    if (end == text.npos || abbreviations.empty())
    {
        return text;
    }
    std::string result = text.substr(0, type);
    std::string_view rest = std::string_view(text).substr(end + 2);
    while (!rest.empty())
    {
        const size_t mark = std::min(rest.find('&'), rest.size());
        result += rest.substr(0, mark);
        rest.remove_prefix(mark);
        const size_t last = rest.find(';');
        const auto found = last != rest.npos ? abbreviations.find(rest.substr(1, last - 1)) : abbreviations.end();
        if (found != abbreviations.end())
        {
            result += found->second;
            rest.remove_prefix(last + 1);
        }
        else if (!rest.empty())
        {
            result += '&'; // of something that every reader knows
            rest.remove_prefix(1);
        }
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, result.size() > kLongestText);
    }
    return result;
}

// The library keeps the fonts for all pictures, and some programs open several of them at the same time.
std::unique_lock<std::mutex> WaitForLibrary()
{
    static std::mutex mutex;
    return std::unique_lock(mutex);
}

bool IsCompressed(std::span<const uint8_t> file) noexcept
{
    return file.size() > 2 && file[0] == 0x1f && file[1] == 0x8b;
}

std::string Decompress(std::span<const uint8_t> file)
{
    z_stream stream{};
    THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK);
    const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
    stream.next_in = const_cast<uint8_t*>(file.data());
    stream.avail_in = static_cast<uInt>(file.size());
    std::string text(std::min(4 * file.size(), kLongestText), '\0');
    size_t length = 0;
    for (int result = Z_OK; result != Z_STREAM_END;)
    {
        if (length == text.size())
        {
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length == kLongestText);
            text.resize(std::min(2 * length, kLongestText));
        }
        const size_t space = text.size() - length;
        stream.next_out = reinterpret_cast<uint8_t*>(text.data() + length);
        stream.avail_out = static_cast<uInt>(space);
        result = inflate(&stream, Z_NO_FLUSH);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, result != Z_OK && result != Z_STREAM_END);
        length += space - stream.avail_out;
    }
    text.resize(length);
    return text;
}

} // namespace

bool IsCompressedText(std::span<const uint8_t> beginning) noexcept
{
    z_stream stream{};
    if (!IsCompressed(beginning) || inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK)
    {
        return false;
    }
    std::array<uint8_t, 4> text{};
    stream.next_in = const_cast<uint8_t*>(beginning.data());
    stream.avail_in = static_cast<uInt>(beginning.size());
    stream.next_out = text.data();
    stream.avail_out = static_cast<uInt>(text.size());
    inflate(&stream, Z_SYNC_FLUSH);
    inflateEnd(&stream);
    constexpr uint8_t kByteOrder = 0xef;
    return text[0] == '<' || (text[0] == kByteOrder && text[3] == '<');
}

SvgReader::SvgReader(std::unique_ptr<InputStream> input)
{
    const PacketPtr file = ReadWhole(*input);
    const std::span<const uint8_t> data(file->data, static_cast<size_t>(file->size));
    std::string text = IsCompressed(data) ? Decompress(data) : std::string(data.begin(), data.end());
    constexpr std::string_view kByteOrder = "\xef\xbb\xbf";
    if (text.starts_with(kByteOrder))
    {
        text.erase(0, kByteOrder.size());
    }
    text = WriteOut(text);
    const auto lock = WaitForLibrary();
    m_document = lunasvg::Document::loadFromData(text);
    THROW_HR_IF_NULL(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, m_document);

    // Many are drawn as icons with 16 or 24 pixels. Whoever opens one wants to see more than that.
    constexpr float kSmallest = 1024;
    constexpr float kLargest = 8192;
    const float width = m_document->width();
    const float height = m_document->height();
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !(width > 0 && height > 0 && std::isfinite(width) && std::isfinite(height)));
    const float longer = std::max(width, height);
    const float scale = std::clamp(longer, kSmallest, kLargest) / longer;
    m_width = std::max(1, static_cast<int>(std::lround(width * scale)));
    m_height = std::max(1, static_cast<int>(std::lround(height * scale)));
}

SvgReader::~SvgReader() = default;

Picture SvgReader::Decode(int maxSize)
{
    const int longer = std::max(m_width, m_height);
    const double scale = maxSize > 0 && maxSize < longer ? static_cast<double>(maxSize) / longer : 1.0;
    Picture picture{
        .width = std::max(1, static_cast<int>(std::lround(m_width * scale))),
        .height = std::max(1, static_cast<int>(std::lround(m_height * scale))),
        .hasAlpha = true,
    };
    const auto lock = WaitForLibrary();
    const lunasvg::Bitmap bitmap = m_document->renderToBitmap(picture.width, picture.height);
    THROW_HR_IF(E_OUTOFMEMORY, bitmap.isNull());

    // There, the colours are multiplied by the opacity.
    const size_t rowBytes = size_t{4} * picture.width;
    picture.pixels.resize(rowBytes * picture.height);
    for (int y = 0; y < picture.height; ++y)
    {
        const uint8_t* source = bitmap.data() + ptrdiff_t{bitmap.stride()} * y;
        uint8_t* target = picture.pixels.data() + rowBytes * y;
        for (int x = 0; x < picture.width; ++x, source += 4, target += 4)
        {
            const unsigned alpha = source[3];
            for (int channel = 0; channel < 3; ++channel)
            {
                const unsigned value = alpha > 0 ? (source[channel] * 255u + alpha / 2) / alpha : 0u;
                target[channel] = static_cast<uint8_t>(std::min(value, 255u));
            }
            target[3] = static_cast<uint8_t>(alpha);
        }
    }
    return picture;
}

} // namespace lc
