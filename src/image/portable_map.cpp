#include "pch.h"

#include "image/portable_map.h"

#include <charconv>
#include <format>

#include <wincodec.h>

namespace lc
{
namespace
{

class TextReader
{
public:
    explicit TextReader(std::span<const uint8_t> text) : m_text(reinterpret_cast<const char*>(text.data()), text.size())
    {
    }

    // Empty at the end. A bit does not need a space behind it.
    std::string_view Word(bool isBit = false) noexcept
    {
        SkipSpace();
        const size_t length =
            isBit ? std::min<size_t>(1, m_text.size()) : std::min(m_text.find_first_of(kSpace), m_text.size());
        const std::string_view word = m_text.substr(0, length);
        m_text.remove_prefix(length);
        return word;
    }

    // What is no number is 0, for example "nan".
    static int64_t ToNumber(std::string_view word) noexcept
    {
        int64_t number = 0;
        std::from_chars(word.data(), word.data() + word.size(), number);
        return number;
    }

private:
    static constexpr std::string_view kSpace = " \t\r\n\v\f";

    // Everything behind a # is a remark.
    void SkipSpace() noexcept
    {
        while (!m_text.empty())
        {
            m_text.remove_prefix(std::min(m_text.find_first_not_of(kSpace), m_text.size()));
            if (!m_text.starts_with('#'))
            {
                return;
            }
            m_text.remove_prefix(std::min(m_text.find('\n'), m_text.size()));
        }
    }

    std::string_view m_text;
};

} // namespace

bool IsPortableText(std::span<const uint8_t> file) noexcept
{
    return file.size() > 2 && file[0] == 'P' && file[1] >= '1' && file[1] <= '3';
}

std::vector<uint8_t> PackPortableText(std::span<const uint8_t> file)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !IsPortableText(file));
    const char kind = static_cast<char>(file[1]);
    const bool isBits = kind == '1';
    TextReader reader(file.subspan(2));
    constexpr int64_t kLongestSide = 65535;
    const int64_t width = TextReader::ToNumber(reader.Word());
    const int64_t height = TextReader::ToNumber(reader.Word());
    const int64_t most = isBits ? 1 : TextReader::ToNumber(reader.Word());
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                width < 1 || height < 1 || most < 1 || width > kLongestSide || height > kLongestSide || most > 65535);
    // The end may be missing, but a few numbers do not become a picture with millions of pixels.
    const int64_t numbers = width * height * (kind == '3' ? 3 : 1);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, numbers > static_cast<int64_t>(file.size()) * 8);

    // As bits, the numbers of a row begin with a new byte, and 1 is black.
    std::string header = isBits ? std::format("P4\n{} {}\n", width, height)
                                : std::format("P{}\n{} {}\n{}\n", kind == '2' ? 5 : 6, width, height, most);
    std::vector<uint8_t> packed(header.begin(), header.end());
    const size_t rowBytes = static_cast<size_t>((width + 7) / 8);
    const size_t begin = packed.size();
    packed.resize(isBits ? begin + rowBytes * static_cast<size_t>(height) : begin);
    packed.reserve(begin + static_cast<size_t>(numbers) * (most > 255 ? 2 : 1));
    for (int64_t i = 0; i < numbers; ++i)
    {
        const std::string_view word = reader.Word(isBits);
        const int64_t number = std::clamp<int64_t>(TextReader::ToNumber(word), 0, most);
        if (isBits)
        {
            const size_t place = begin + rowBytes * static_cast<size_t>(i / width) + static_cast<size_t>(i % width / 8);
            packed[place] |= static_cast<uint8_t>(number << (7 - i % width % 8));
            continue;
        }
        if (most > 255)
        {
            packed.push_back(static_cast<uint8_t>(number >> 8));
        }
        packed.push_back(static_cast<uint8_t>(number));
    }
    return packed;
}

} // namespace lc
