#include "pch.h"

#include "image/nbt_file.h"

#include <bit>
#include <cmath>

#include <wincodec.h>

namespace lc
{
namespace
{

using Bytes = std::span<const uint8_t>;

uint64_t ReadNumber(Bytes data, bool isLowestFirst) noexcept
{
    uint64_t number = 0;
    for (size_t i = 0; i < data.size(); ++i)
    {
        number = number << 8 | data[isLowestFirst ? data.size() - 1 - i : i];
    }
    return number;
}

int64_t WithSign(uint64_t number, size_t size) noexcept
{
    const auto unused = static_cast<int>(64 - 8 * size);
    return static_cast<int64_t>(number << unused) >> unused;
}

size_t SizeOf(Tag::Kind kind) noexcept
{
    switch (kind)
    {
    case Tag::Kind::Byte:
    case Tag::Kind::Bytes:
        return 1;
    case Tag::Kind::Short:
        return 2;
    case Tag::Kind::Int:
    case Tag::Kind::Ints:
    case Tag::Kind::Float:
        return 4;
    default:
        return 8;
    }
}

} // namespace

class Tag::Parser
{
public:
    Parser(Bytes file, bool isLowestFirst) : m_rest(file), m_isLowestFirst(isLowestFirst) {}

    Tag Read()
    {
        const Kind kind = ReadKind();
        const std::string_view name = ReadText();
        Tag tag = ReadValue(kind, 0);
        tag.m_name = name;
        return tag;
    }

private:
    static void Require(bool isRight) { THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight); }

    Bytes Take(size_t count)
    {
        Require(count <= m_rest.size());
        const Bytes taken = m_rest.first(count);
        m_rest = m_rest.subspan(count);
        return taken;
    }

    int64_t TakeNumber(size_t size) { return WithSign(ReadNumber(Take(size), m_isLowestFirst), size); }

    Kind ReadKind()
    {
        const uint8_t kind = Take(1)[0];
        Require(kind <= static_cast<uint8_t>(Kind::Longs));
        return static_cast<Kind>(kind);
    }

    std::string_view ReadText()
    {
        const auto length = static_cast<size_t>(ReadNumber(Take(2), m_isLowestFirst));
        const Bytes text = Take(length);
        return {reinterpret_cast<const char*>(text.data()), text.size()};
    }

    size_t ReadCount()
    {
        const int64_t count = TakeNumber(4);
        return static_cast<size_t>(std::max<int64_t>(count, 0));
    }

    Tag ReadValue(Kind kind, int depth)
    {
        constexpr int kDeepest = 64;
        constexpr size_t kMostTags = 20'000'000;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), ++m_tags > kMostTags);
        Require(depth < kDeepest);
        Tag tag;
        tag.m_kind = kind;
        tag.m_isLowestFirst = m_isLowestFirst;
        const size_t size = SizeOf(kind);
        switch (kind)
        {
        case Kind::Byte:
        case Kind::Short:
        case Kind::Int:
        case Kind::Long:
            tag.m_number = TakeNumber(size);
            break;
        case Kind::Float:
        case Kind::Double:
        {
            const uint64_t bits = ReadNumber(Take(size), m_isLowestFirst);
            const double number =
                kind == Kind::Float ? std::bit_cast<float>(static_cast<uint32_t>(bits)) : std::bit_cast<double>(bits);
            tag.m_number = std::abs(number) < 1e15 ? static_cast<int64_t>(number) : 0;
            break;
        }
        case Kind::Text:
        {
            const std::string_view text = ReadText();
            tag.m_data = {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
            break;
        }
        case Kind::Bytes:
        case Kind::Ints:
        case Kind::Longs:
        {
            const size_t count = ReadCount();
            Require(count <= m_rest.size() / size);
            tag.m_data = Take(count * size);
            break;
        }
        case Kind::List:
        {
            const Kind inside = ReadKind();
            const size_t count = ReadCount();
            Require(count <= m_rest.size() || inside == Kind::Nothing);
            for (size_t i = 0; i < count && inside != Kind::Nothing; ++i)
            {
                tag.m_items.push_back(ReadValue(inside, depth + 1));
            }
            break;
        }
        case Kind::Group:
            for (Kind inside = ReadKind(); inside != Kind::Nothing; inside = ReadKind())
            {
                const std::string_view name = ReadText();
                tag.m_items.push_back(ReadValue(inside, depth + 1));
                tag.m_items.back().m_name = name;
            }
            break;
        default:
            break;
        }
        return tag;
    }

    Bytes m_rest;
    bool m_isLowestFirst;
    size_t m_tags = 0;
};

Tag Tag::Parse(std::span<const uint8_t> file, bool isLowestFirst)
{
    return Parser(file, isLowestFirst).Read();
}

std::string_view Tag::Text() const noexcept
{
    return m_kind == Kind::Text ? std::string_view(reinterpret_cast<const char*>(m_data.data()), m_data.size())
                                : std::string_view();
}

const Tag& Tag::operator[](std::string_view name) const noexcept
{
    static const Tag nothing;
    const auto found = std::ranges::find(m_items, name, &Tag::m_name);
    return m_kind == Kind::Group && found != m_items.end() ? *found : nothing;
}

const Tag& Tag::operator[](size_t index) const noexcept
{
    static const Tag nothing;
    return index < m_items.size() ? m_items[index] : nothing;
}

size_t Tag::Count() const noexcept
{
    const bool isPlain = m_kind == Kind::Bytes || m_kind == Kind::Ints || m_kind == Kind::Longs;
    return isPlain ? m_data.size() / SizeOf(m_kind) : m_items.size();
}

int64_t Tag::NumberAt(size_t index) const noexcept
{
    if (m_kind == Kind::List)
    {
        return (*this)[index].Number();
    }
    const size_t size = SizeOf(m_kind);
    return index < Count() ? WithSign(ReadNumber(m_data.subspan(index * size, size), m_isLowestFirst), size) : 0;
}

} // namespace lc
