#include "pch.h"

#include "image/usd_layer.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <set>

#include <wincodec.h>

#include "image/half.h"

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Property = UsdLayer::Property;
using Reference = UsdLayer::Reference;
using Thing = UsdLayer::Thing;

constexpr int kDeepest = 120;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

// --- Text ----------------------------------------------------------------------------------------------------------

class TextLayer final : public UsdLayer
{
public:
    explicit TextLayer(std::string_view text) : m_text(text)
    {
        SkipSpaces();
        if (Peek() == '(')
        {
            const std::string_view about = TakeBlock();
            m_isThirdUp = about.find("upAxis = \"Z\"") != about.npos;
            const size_t place = about.find("defaultPrim");
            m_main = place != about.npos ? std::string(InQuotes(about.substr(place))) : "";
            const size_t others = std::min(about.find("subLayers"), about.size());
            m_others = ReadWords(about.substr(others, about.find(']', others) - others));
        }
        ReadThings(m_root, {}, 0);
    }

    std::vector<float> Numbers(const Property* property) const override
    {
        std::vector<float> numbers = ReadNumbers<float>(property);
        // The number for the angle comes first in a text.
        for (size_t i = 0; i + 4 <= numbers.size() && property->kind.starts_with("quat"); i += 4)
        {
            std::rotate(&numbers[i], &numbers[i] + 1, &numbers[i] + 4);
        }
        return numbers;
    }
    std::vector<int32_t> Integers(const Property* property) const override { return ReadNumbers<int32_t>(property); }
    std::vector<std::string> Words(const Property* property) const override
    {
        return ReadWords(property ? property->text : std::string_view());
    }

private:
    static std::vector<std::string> ReadWords(std::string_view text)
    {
        std::vector<std::string> words;
        for (size_t place = text.find_first_of("\"@'"); place != text.npos; place = text.find_first_of("\"@'", place))
        {
            const size_t end = std::min(text.find(text[place], place + 1), text.size());
            words.emplace_back(text.substr(place + 1, end - place - 1));
            place = std::min(end + 1, text.size());
        }
        return words;
    }

    template <typename Number>
    static std::vector<Number> ReadNumbers(const Property* property)
    {
        std::vector<Number> numbers;
        const std::string_view text = property ? property->text : std::string_view();
        const char* place = text.data();
        const char* const end = place + text.size();
        while (place < end)
        {
            Number number{};
            const auto [next, error] = std::from_chars(place, end, number);
            if (error == std::errc())
            {
                numbers.push_back(number);
                place = next;
            }
            else
            {
                ++place;
            }
        }
        return numbers;
    }

    char Peek() const noexcept { return m_place < m_text.size() ? m_text[m_place] : '\0'; }

    void SkipSpaces() noexcept
    {
        while (m_place < m_text.size())
        {
            const char letter = m_text[m_place];
            if (letter == '#')
            {
                m_place = std::min(m_text.find('\n', m_place), m_text.size());
            }
            else if (letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n' || letter == ';' ||
                     letter == ',')
            {
                ++m_place;
            }
            else
            {
                break;
            }
        }
    }

    static std::string_view InQuotes(std::string_view text) noexcept
    {
        const size_t begin = text.find_first_of("\"'");
        return begin == text.npos ? std::string_view()
                                  : text.substr(begin + 1, text.find(text[begin], begin + 1) - begin - 1);
    }

    // Moves behind a text in quotes or an address between signs.
    void SkipQuoted() noexcept
    {
        const char sign = Peek();
        const std::string three(3, sign);
        const bool isLong = m_text.substr(m_place).starts_with(three);
        const size_t begin = m_place + (isLong ? 3 : 1);
        size_t end = isLong ? m_text.find(three, begin) : m_text.find(sign, begin);
        while (!isLong && end != m_text.npos && sign != '@' && end > 0 && m_text[end - 1] == '\\')
        {
            end = m_text.find(sign, end + 1);
        }
        m_place = end == m_text.npos ? m_text.size() : end + (isLong ? 3 : 1);
    }

    // Everything between brackets, whatever it is
    std::string_view TakeBlock() noexcept
    {
        const size_t begin = m_place;
        int depth = 0;
        while (m_place < m_text.size())
        {
            const char letter = m_text[m_place];
            if (letter == '"' || letter == '\'' || letter == '@')
            {
                SkipQuoted();
                continue;
            }
            if (letter == '#')
            {
                SkipSpaces();
                continue;
            }
            ++m_place;
            depth += letter == '(' || letter == '[' || letter == '{' ? 1 : 0;
            depth -= letter == ')' || letter == ']' || letter == '}' ? 1 : 0;
            if (depth <= 0)
            {
                break;
            }
        }
        return m_text.substr(begin, m_place - begin);
    }

    std::string_view TakeWord() noexcept
    {
        SkipSpaces();
        const size_t begin = m_place;
        const size_t end = std::min(m_text.find_first_of(" \t\r\n=({[;,\"", begin), m_text.size());
        // A list has two brackets behind its kind.
        m_place = m_text.substr(end).starts_with("[]") ? end + 2 : end;
        return m_text.substr(begin, m_place - begin);
    }

    // What is said about something that its variants need: which one of them is meant
    void ReadThings(Thing& parent, std::string_view about, int depth)
    {
        Require(depth < kDeepest);
        for (SkipSpaces(); m_place < m_text.size() && Peek() != '}'; SkipSpaces())
        {
            const size_t before = m_place;
            const std::string_view word = TakeWord();
            if (word == "def" || word == "over" || word == "class")
            {
                ReadThing(parent, word == "def", depth);
            }
            else if (word == "variantSet")
            {
                ReadVariants(parent, about, depth);
            }
            else if (word == "reorder")
            {
                TakeWord();
                SkipSpaces();
                m_place += Peek() == '=' ? 1 : 0;
                SkipSpaces();
                TakeBlock();
            }
            else
            {
                ReadProperty(parent, word);
            }
            m_place += m_place == before ? 1 : 0; // Nobody knows what this is.
        }
        m_place += Peek() == '}' ? 1 : 0;
    }

    void ReadThing(Thing& parent, bool isThere, int depth)
    {
        SkipSpaces();
        const std::string_view kind = Peek() == '"' ? std::string_view() : TakeWord();
        SkipSpaces();
        const size_t begin = m_place;
        SkipQuoted();
        const std::string_view name = InQuotes(m_text.substr(begin, m_place - begin));
        // A variant can say more about something that is already there.
        const auto known = std::ranges::find(parent.things, name, &Thing::name);
        const bool isNew = known == parent.things.end();
        Thing& thing = isNew ? parent.things.emplace_back() : *known;
        thing.isThere = isThere || (!isNew && thing.isThere);
        thing.kind = thing.kind.empty() ? kind : thing.kind;
        thing.name = name;
        thing.path = parent.path + "/" + std::string(name);
        SkipSpaces();
        std::string_view about;
        if (Peek() == '(')
        {
            about = TakeBlock();
            thing.isThere = thing.isThere && about.find("active = false") == about.npos;
            ReadReferences(about, thing);
        }
        SkipSpaces();
        if (Peek() == '{')
        {
            ++m_place;
            ReadThings(thing, about, depth + 1);
        }
    }

    static void ReadReferences(std::string_view about, Thing& thing)
    {
        for (const std::string_view word : {"references"sv, "payload"sv})
        {
            for (size_t place = about.find(word); place != about.npos; place = about.find(word, place + 1))
            {
                const size_t line = std::min(about.find('\n', about.find(']', place)), about.size());
                const size_t end = std::min(about.find('\n', place), about.size());
                const bool isList = about.substr(place, end - place).find('[') != about.npos;
                const std::string_view text = about.substr(place, (isList ? line : end) - place);
                const size_t file = text.find('@');
                const size_t path = text.find('<');
                Reference reference;
                if (file != text.npos)
                {
                    reference.file = text.substr(file + 1, text.find('@', file + 1) - file - 1);
                }
                if (path != text.npos)
                {
                    reference.path = text.substr(path + 1, text.find('>', path) - path - 1);
                }
                if (!reference.file.empty() || !reference.path.empty())
                {
                    thing.references.push_back(std::move(reference));
                }
            }
        }
    }

    // Which one of the variants somebody has chosen, or nothing
    static std::string_view FindChoice(std::string_view about, std::string_view set) noexcept
    {
        const size_t begin = std::min(about.find("variants"), about.size());
        const std::string_view choices = about.substr(begin, about.find('}', begin) - begin);
        for (size_t place = choices.find(set); place != choices.npos; place = choices.find(set, place + 1))
        {
            const size_t sign = choices.find_first_not_of(" \"'", place + set.size());
            if (sign != choices.npos && choices[sign] == '=')
            {
                return InQuotes(choices.substr(sign));
            }
        }
        return {};
    }

    void ReadVariants(Thing& parent, std::string_view choices, int depth)
    {
        SkipSpaces();
        const size_t begin = m_place;
        SkipQuoted();
        const std::string_view choice = FindChoice(choices, InQuotes(m_text.substr(begin, m_place - begin)));
        SkipSpaces();
        m_place += Peek() == '=' ? 1 : 0;
        SkipSpaces();
        m_place += Peek() == '{' ? 1 : 0;
        bool isChosen = false;
        for (SkipSpaces(); m_place < m_text.size() && Peek() != '}'; SkipSpaces())
        {
            const size_t place = m_place;
            SkipQuoted();
            // The first one, if nobody has said anything else
            const std::string_view name = InQuotes(m_text.substr(place, m_place - place));
            const bool isMeant = !isChosen && (choice.empty() || name == choice);
            isChosen = isChosen || isMeant;
            SkipSpaces();
            std::string_view about;
            if (Peek() == '(')
            {
                about = TakeBlock();
                SkipSpaces();
            }
            if (!isMeant)
            {
                TakeBlock();
                continue;
            }
            ReadReferences(about, parent);
            if (Peek() == '{')
            {
                ++m_place;
                ReadThings(parent, about, depth + 1);
            }
        }
        m_place += Peek() == '}' ? 1 : 0;
    }

    // The first of the values that something has as time goes on
    static std::string_view FindFirstValue(std::string_view film) noexcept
    {
        const size_t place = std::min(film.find_first_not_of(" \t\r\n", film.find(':') + 1), film.size());
        int depth = 0;
        size_t end = place;
        for (bool isQuoted = false; end < film.size(); ++end)
        {
            const char letter = film[end];
            isQuoted = isQuoted != (letter == '"');
            depth += !isQuoted && (letter == '(' || letter == '[') ? 1 : 0;
            depth -= !isQuoted && (letter == ')' || letter == ']') ? 1 : 0;
            if (!isQuoted && depth <= 0 && (letter == ',' || letter == '}'))
            {
                break;
            }
        }
        return film.substr(place, end - place);
    }

    void ReadProperty(Thing& thing, std::string_view word)
    {
        std::string_view name = word;
        std::string_view kind;
        for (SkipSpaces(); m_place < m_text.size() && Peek() != '=' && Peek() != '(' && Peek() != '}'; SkipSpaces())
        {
            const size_t before = m_place;
            const std::string_view next = TakeWord();
            if (m_place == before)
            {
                return;
            }
            kind = std::exchange(name, next);
            // What follows on another line belongs to something else.
            const size_t rest = m_text.find_first_not_of(" \t\r", m_place);
            if (rest != m_text.npos && m_text[rest] == '\n')
            {
                break;
            }
        }
        SkipSpaces();
        Property found;
        if (Peek() == '=')
        {
            ++m_place;
            SkipSpaces();
            const size_t begin = m_place;
            if (Peek() == '[' || Peek() == '(' || Peek() == '{')
            {
                TakeBlock();
            }
            else if (Peek() == '"' || Peek() == '\'' || Peek() == '@')
            {
                SkipQuoted();
            }
            else
            {
                m_place = std::min(m_text.find_first_of("\r\n(;", begin), m_text.size());
            }
            found.text = m_text.substr(begin, m_place - begin);
            found.hasValue = true;
            for (size_t path = found.text.find('<'); path != found.text.npos; path = found.text.find('<', path + 1))
            {
                const std::string_view target = found.text.substr(path + 1, found.text.find('>', path) - path - 1);
                found.target.empty() ? found.target = target : found.others.emplace_back(target);
            }
            SkipSpaces();
        }
        if (Peek() == '(')
        {
            const std::string_view about = TakeBlock();
            const size_t place = about.find("interpolation");
            found.order = place != about.npos ? InQuotes(about.substr(place)) : std::string_view();
        }
        found.kind = kind;
        found.isFilm = name.ends_with(".timeSamples");
        found.text = found.isFilm ? FindFirstValue(found.text) : found.text;
        found.hasValue = found.hasValue && !name.ends_with(".connect");
        name = name.substr(0, found.isFilm || !found.target.empty() ? name.rfind('.') : name.npos);
        Add(thing.properties[name], std::move(found));
    }

    const std::string_view m_text;
    size_t m_place = 0;
};

// --- Pieces --------------------------------------------------------------------------------------------------------

// Frequent pieces are only there once, and the others say how far away the same is. This is the format LZ4.
std::vector<uint8_t> UnpackBlock(std::span<const uint8_t> packed, size_t most)
{
    std::vector<uint8_t> data;
    data.reserve(std::min<size_t>(most, packed.size() * 8));
    size_t place = 0;
    const auto takeLength = [&](size_t length) {
        if (length == 15)
        {
            uint8_t more = 255;
            while (more == 255)
            {
                Require(place < packed.size());
                more = packed[place++];
                length += more;
            }
        }
        return length;
    };
    while (place < packed.size())
    {
        const uint8_t token = packed[place++];
        const size_t count = takeLength(token >> 4);
        Require(count <= packed.size() - place && count <= most - data.size());
        data.insert(data.end(), packed.begin() + static_cast<ptrdiff_t>(place),
                    packed.begin() + static_cast<ptrdiff_t>(place + count));
        place += count;
        if (place >= packed.size())
        {
            break;
        }
        Require(place + 2 <= packed.size());
        const size_t distance = packed[place] | packed[place + 1] << 8;
        place += 2;
        const size_t length = takeLength(token & 15) + 4;
        Require(distance > 0 && distance <= data.size() && length <= most - data.size());
        for (size_t i = 0; i < length; ++i)
        {
            data.push_back(data[data.size() - distance]);
        }
    }
    return data;
}

std::vector<uint8_t> Unpack(std::span<const uint8_t> packed, size_t most)
{
    Require(!packed.empty());
    const int parts = packed[0];
    packed = packed.subspan(1);
    if (parts == 0)
    {
        return UnpackBlock(packed, most);
    }
    std::vector<uint8_t> data;
    for (int i = 0; i < parts; ++i)
    {
        int32_t length = 0;
        Require(packed.size() >= sizeof(length));
        memcpy(&length, packed.data(), sizeof(length));
        packed = packed.subspan(sizeof(length));
        Require(length > 0 && static_cast<size_t>(length) <= packed.size());
        const std::vector<uint8_t> part = UnpackBlock(packed.first(static_cast<size_t>(length)), most - data.size());
        data.insert(data.end(), part.begin(), part.end());
        packed = packed.subspan(static_cast<size_t>(length));
    }
    return data;
}

// See https://github.com/PixarAnimationStudios/OpenUSD/blob/dev/pxr/usd/sdf/crateFile.cpp.
class CrateLayer final : public UsdLayer
{
public:
    static constexpr std::string_view kMark = "PXR-USDC";

    explicit CrateLayer(std::span<const uint8_t> data) : m_data(data)
    {
        Require(data.size() >= 88);
        m_version = data[8] << 16 | data[9] << 8 | data[10];
        Require(m_version >= 0x000400 && m_version < 0x010000);
        auto place = static_cast<size_t>(At<uint64_t>(16));
        std::map<std::string, std::span<const uint8_t>, std::less<>> sections;
        for (uint64_t left = Take<uint64_t>(place); left > 0 && left < 64; --left)
        {
            const std::string name(ToText(Part(place, 16)).data(), strnlen(ToText(Part(place, 16)).data(), 16));
            const auto begin = At<uint64_t>(place + 16);
            const auto length = At<uint64_t>(place + 24);
            sections[name] = Part(begin, length);
            place += 32;
        }
        ReadTokens(sections["TOKENS"]);
        ReadStrings(sections["STRINGS"]);
        ReadFields(sections["FIELDS"], sections["FIELDSETS"]);
        ReadPaths(sections["PATHS"]);
        ReadSpecs(sections["SPECS"]);
    }

    std::vector<float> Numbers(const Property* property) const override
    {
        std::vector<float> numbers;
        if (!property || !property->hasValue)
        {
            return numbers;
        }
        const Value value(property->value);
        switch (value.kind)
        {
        case Kind::Half:
            return ReadReal(value, 1, 2);
        case Kind::Float:
            return ReadReal(value, 1, 4);
        case Kind::Double:
            return ReadReal(value, 1, 8);
        case Kind::Matrix4d:
            return ReadReal(value, 16, 8);
        case Kind::Quatd:
        case Kind::Vec4d:
            return ReadReal(value, 4, 8);
        case Kind::Quatf:
        case Kind::Vec4f:
            return ReadReal(value, 4, 4);
        case Kind::Quath:
        case Kind::Vec4h:
            return ReadReal(value, 4, 2);
        case Kind::Vec2d:
            return ReadReal(value, 2, 8);
        case Kind::Vec2f:
            return ReadReal(value, 2, 4);
        case Kind::Vec2h:
            return ReadReal(value, 2, 2);
        case Kind::Vec3d:
            return ReadReal(value, 3, 8);
        case Kind::Vec3f:
            return ReadReal(value, 3, 4);
        case Kind::Vec3h:
            return ReadReal(value, 3, 2);
        default:
            return numbers;
        }
    }

    std::vector<int32_t> Integers(const Property* property) const override
    {
        if (!property || !property->hasValue)
        {
            return {};
        }
        const Value value(property->value);
        if (value.kind != Kind::Int && value.kind != Kind::UInt && value.kind != Kind::Bool)
        {
            return {};
        }
        if (!value.isArray)
        {
            return {static_cast<int32_t>(value.payload)};
        }
        auto place = static_cast<size_t>(value.payload);
        const size_t count = TakeCount(place);
        if (value.isPacked && count >= kLeastPacked)
        {
            return TakeIntegers(place, count);
        }
        const std::span<const uint8_t> part = Part(place, count * sizeof(int32_t));
        std::vector<int32_t> numbers(count);
        memcpy(numbers.data(), part.data(), part.size());
        return numbers;
    }

    std::vector<std::string> Words(const Property* property) const override
    {
        std::vector<std::string> words;
        if (!property || !property->hasValue)
        {
            return words;
        }
        const Value value(property->value);
        if (value.kind != Kind::Token && value.kind != Kind::String && value.kind != Kind::AssetPath)
        {
            return words;
        }
        const auto add = [&](uint32_t index) {
            words.emplace_back(value.kind == Kind::String ? StringAt(index) : TokenAt(index));
        };
        if (!value.isArray)
        {
            add(static_cast<uint32_t>(value.payload));
            return words;
        }
        auto place = static_cast<size_t>(value.payload);
        for (size_t left = TakeCount(place); left > 0; --left)
        {
            add(Take<uint32_t>(place));
        }
        return words;
    }

private:
    enum class Kind : uint8_t
    {
        Bool = 1,
        Int = 3,
        UInt = 4,
        Half = 7,
        Float = 8,
        Double = 9,
        String = 10,
        Token = 11,
        AssetPath = 12,
        Matrix4d = 15,
        Quatd = 16,
        Quatf = 17,
        Quath = 18,
        Vec2d = 19,
        Vec2f = 20,
        Vec2h = 21,
        Vec3d = 23,
        Vec3f = 24,
        Vec3h = 25,
        Vec4d = 27,
        Vec4f = 28,
        Vec4h = 29,
        PathList = 34,
        ReferenceList = 35,
        TokenVector = 41,
        Specifier = 42,
        Choices = 45,
        TimeSamples = 46,
        Payload = 47,
        StringVector = 50,
        PayloadList = 55,
    };
    // What a value is, and where. Short ones are there themselves.
    struct Value
    {
        explicit Value(uint64_t bits) noexcept
            : kind(static_cast<Kind>(bits >> 48 & 0xff)), isArray((bits >> 63 & 1) != 0),
              isInside((bits >> 62 & 1) != 0), isPacked((bits >> 61 & 1) != 0), payload(bits & 0xffff'ffff'ffff)
        {
        }
        Kind kind;
        bool isArray;
        bool isInside;
        bool isPacked;
        uint64_t payload;
    };
    struct Field
    {
        std::string_view name;
        uint64_t value = 0;
    };

    static constexpr size_t kLeastPacked = 16;

    std::span<const uint8_t> Part(uint64_t place, uint64_t length) const
    {
        Require(place <= m_data.size() && length <= m_data.size() - place);
        return m_data.subspan(static_cast<size_t>(place), static_cast<size_t>(length));
    }
    template <typename Number>
    Number At(uint64_t place) const
    {
        Number number{};
        memcpy(&number, Part(place, sizeof(number)).data(), sizeof(number));
        return number;
    }
    template <typename Number>
    Number Take(size_t& place) const
    {
        const Number number = At<Number>(place);
        place += sizeof(number);
        return number;
    }

    // --- Values ------------------------------------------------------------------------------------------------------

    size_t TakeCount(size_t& place) const
    {
        if (m_version < 0x000500)
        {
            Take<uint32_t>(place); // of dimensions
        }
        const uint64_t count = m_version < 0x000700 ? Take<uint32_t>(place) : Take<uint64_t>(place);
        Require(count <= m_data.size() * 64);
        return static_cast<size_t>(count);
    }

    // Every number is the difference to the last one. The most frequent difference takes two bits.
    static std::vector<int32_t> UnpackIntegers(std::span<const uint8_t> packed, size_t count)
    {
        constexpr size_t kMost = 100'000'000;
        Require(count <= kMost);
        const std::vector<uint8_t> data =
            Unpack(packed, sizeof(int32_t) + (count * 2 + 7) / 8 + count * sizeof(int32_t));
        const size_t codes = sizeof(int32_t);
        size_t place = codes + (count * 2 + 7) / 8;
        Require(place <= data.size());
        const auto take = [&]<typename Number>(Number number) {
            Require(place + sizeof(number) <= data.size());
            memcpy(&number, &data[place], sizeof(number));
            place += sizeof(number);
            return static_cast<uint32_t>(static_cast<int32_t>(number));
        };
        uint32_t common = 0;
        memcpy(&common, data.data(), sizeof(common));
        std::vector<int32_t> numbers(count);
        uint32_t last = 0;
        for (size_t i = 0; i < count; ++i)
        {
            const int code = data[codes + i / 4] >> (2 * (i % 4)) & 3;
            last += code == 0 ? common : code == 1 ? take(int8_t{}) : code == 2 ? take(int16_t{}) : take(int32_t{});
            numbers[i] = static_cast<int32_t>(last);
        }
        return numbers;
    }
    std::vector<int32_t> TakeIntegers(size_t& place, size_t count) const
    {
        const auto length = Take<uint64_t>(place);
        const std::vector<int32_t> numbers = UnpackIntegers(Part(place, length), count);
        place += static_cast<size_t>(length);
        return numbers;
    }

    static float ToFloat(const uint8_t* data, size_t width) noexcept
    {
        if (width == 2)
        {
            uint16_t number = 0;
            memcpy(&number, data, sizeof(number));
            return HalfToFloat(number);
        }
        if (width == 4)
        {
            float number = 0;
            memcpy(&number, data, sizeof(number));
            return number;
        }
        double number = 0;
        memcpy(&number, data, sizeof(number));
        return static_cast<float>(number);
    }

    std::vector<float> ReadReal(const Value& value, size_t channels, size_t width) const
    {
        std::vector<float> numbers;
        if (value.isArray)
        {
            if (value.payload == 0)
            {
                return numbers; // an empty list
            }
            auto place = static_cast<size_t>(value.payload);
            const size_t count = TakeCount(place);
            if (value.isPacked && channels == 1 && count >= kLeastPacked)
            {
                return ReadPackedReal(place, count, width);
            }
            const std::span<const uint8_t> data = Part(place, uint64_t{count} * channels * width);
            numbers.resize(count * channels);
            for (size_t i = 0; i < numbers.size(); ++i)
            {
                numbers[i] = ToFloat(&data[i * width], width);
            }
            return numbers;
        }
        if (!value.isInside)
        {
            const std::span<const uint8_t> data = Part(value.payload, channels * width);
            for (size_t i = 0; i < channels; ++i)
            {
                numbers.push_back(ToFloat(&data[i * width], width));
            }
            return numbers;
        }
        const auto bits = static_cast<uint32_t>(value.payload);
        if (channels == 1)
        {
            float number = 0;
            memcpy(&number, &bits, sizeof(number));
            return {width == 2 ? HalfToFloat(static_cast<uint16_t>(bits)) : number};
        }
        // Small whole numbers have a byte each. Of a matrix, there are only those that are not 0.
        const auto byteAt = [&](size_t i) { return static_cast<float>(static_cast<int8_t>(value.payload >> (8 * i))); };
        for (size_t i = 0; i < channels; ++i)
        {
            numbers.push_back(channels != 16 ? byteAt(i) : i % 5 == 0 ? byteAt(i / 5) : 0);
        }
        return numbers;
    }

    std::vector<float> ReadPackedReal(size_t place, size_t count, size_t width) const
    {
        const auto kind = static_cast<char>(Take<uint8_t>(place));
        std::vector<float> numbers(count);
        if (kind == 'i')
        {
            std::ranges::transform(TakeIntegers(place, count), numbers.begin(),
                                   [](int32_t number) { return static_cast<float>(number); });
            return numbers;
        }
        Require(kind == 't');
        const auto entries = Take<uint32_t>(place);
        const std::span<const uint8_t> table = Part(place, uint64_t{entries} * width);
        place += table.size();
        std::ranges::transform(TakeIntegers(place, count), numbers.begin(), [&](int32_t index) {
            Require(index >= 0 && static_cast<uint32_t>(index) < entries);
            return ToFloat(&table[static_cast<size_t>(index) * width], width);
        });
        return numbers;
    }

    // --- Lists that everything refers to
    // -------------------------------------------------------------------------------

    std::string_view TokenAt(size_t index) const noexcept
    {
        return index < m_tokens.size() ? m_tokens[index] : std::string_view();
    }
    std::string_view StringAt(size_t index) const noexcept
    {
        return index < m_strings.size() ? TokenAt(m_strings[index]) : std::string_view();
    }

    static size_t PlaceIn(std::span<const uint8_t> section, std::span<const uint8_t> whole) noexcept
    {
        return static_cast<size_t>(section.data() - whole.data());
    }

    void ReadTokens(std::span<const uint8_t> section)
    {
        Require(section.size() >= 24);
        size_t place = PlaceIn(section, m_data);
        const auto count = Take<uint64_t>(place);
        const auto size = Take<uint64_t>(place);
        const auto packed = Take<uint64_t>(place);
        constexpr uint64_t kLargest = 256 * 1024 * 1024;
        Require(size <= kLargest);
        m_text = Unpack(Part(place, packed), static_cast<size_t>(size));
        const std::string_view text = ToText(m_text);
        for (size_t begin = 0; begin < text.size() && m_tokens.size() < count;)
        {
            const size_t end = std::min(text.find('\0', begin), text.size());
            m_tokens.push_back(text.substr(begin, end - begin));
            begin = end + 1;
        }
    }

    void ReadStrings(std::span<const uint8_t> section)
    {
        if (section.size() < 8)
        {
            return;
        }
        size_t place = PlaceIn(section, m_data);
        const auto count = Take<uint64_t>(place);
        Require(count <= section.size() / 4);
        for (uint64_t i = 0; i < count; ++i)
        {
            m_strings.push_back(Take<uint32_t>(place));
        }
    }

    void ReadFields(std::span<const uint8_t> fields, std::span<const uint8_t> sets)
    {
        Require(fields.size() >= 8 && sets.size() >= 8);
        size_t place = PlaceIn(fields, m_data);
        const size_t count = TakeLength(place);
        const std::vector<int32_t> names = TakeIntegers(place, count);
        const auto packed = Take<uint64_t>(place);
        const std::vector<uint8_t> values = Unpack(Part(place, packed), count * sizeof(uint64_t));
        Require(values.size() == count * sizeof(uint64_t));
        m_fields.resize(count);
        for (size_t i = 0; i < count; ++i)
        {
            m_fields[i].name = TokenAt(static_cast<uint32_t>(names[i]));
            memcpy(&m_fields[i].value, &values[i * sizeof(uint64_t)], sizeof(uint64_t));
        }
        place = PlaceIn(sets, m_data);
        const size_t length = TakeLength(place);
        m_sets = TakeIntegers(place, length);
    }

    size_t TakeLength(size_t& place) const
    {
        constexpr uint64_t kMost = 10'000'000;
        const auto length = Take<uint64_t>(place);
        Require(length <= kMost);
        return static_cast<size_t>(length);
    }

    // The tree is written as a list, with the parent before its children. Numbers say where the next one beside
    // something is.
    void ReadPaths(std::span<const uint8_t> section)
    {
        Require(section.size() >= 16);
        size_t place = PlaceIn(section, m_data);
        Take<uint64_t>(place);
        const size_t count = TakeLength(place);
        const std::vector<int32_t> indexes = TakeIntegers(place, count);
        const std::vector<int32_t> names = TakeIntegers(place, count);
        const std::vector<int32_t> jumps = TakeIntegers(place, count);
        m_paths.resize(count);
        struct Branch
        {
            size_t index = 0;
            std::string parent;
        };
        std::vector<Branch> branches = {{0, {}}};
        std::vector<bool> isDone(count);
        while (!branches.empty())
        {
            auto [index, parent] = std::move(branches.back());
            branches.pop_back();
            while (index < count && !isDone[index])
            {
                isDone[index] = true;
                std::string path = parent;
                if (index > 0)
                {
                    const bool isProperty = names[index] < 0;
                    const std::string_view name = TokenAt(static_cast<size_t>(std::abs(int64_t{names[index]})));
                    path = (parent == "/" ? "" : parent) + (isProperty ? "." : "/") + std::string(name);
                }
                else
                {
                    path = "/";
                }
                constexpr size_t kLongest = 4096;
                Require(path.size() < kLongest);
                const auto target = static_cast<uint32_t>(indexes[index]);
                if (target < count)
                {
                    m_paths[target] = path;
                }
                const int32_t jump = jumps[index];
                const bool hasChild = jump > 0 || jump == -1;
                if (jump > 0)
                {
                    branches.push_back({index + static_cast<size_t>(jump), parent});
                }
                if (hasChild)
                {
                    parent = path;
                }
                else if (jump != 0)
                {
                    break;
                }
                ++index;
            }
        }
    }
    std::string PathAt(uint32_t index) const { return index < m_paths.size() ? m_paths[index] : std::string(); }

    // Behind the times, there are the values. In front of each of them, a number says where they are.
    uint64_t FindFirstValue(const Value& film) const
    {
        uint64_t place = film.payload;
        place += At<uint64_t>(place) + sizeof(uint64_t);
        place += At<uint64_t>(place);
        return At<uint64_t>(place) > 0 ? At<uint64_t>(place + sizeof(uint64_t)) : 0;
    }

    // Which items a list has is said by the bits of its first byte. The first ones have to do. Returns how many.
    uint64_t FindItems(const Value& value, size_t& place) const
    {
        place = static_cast<size_t>(value.payload);
        const int bits = Take<uint8_t>(place);
        constexpr int kLists = 0x02 | 0x04 | 0x20 | 0x40; // set, added, put before, and put behind
        return (bits & kLists) != 0 ? Take<uint64_t>(place) : 0;
    }

    using Fields = std::vector<Field>;
    using Properties = std::vector<std::pair<std::string, Fields>>;

    void ReadSpecs(std::span<const uint8_t> section)
    {
        Require(section.size() >= 8);
        size_t place = PlaceIn(section, m_data);
        const size_t count = TakeLength(place);
        const std::vector<int32_t> paths = TakeIntegers(place, count);
        const std::vector<int32_t> sets = TakeIntegers(place, count);
        TakeIntegers(place, count); // what they are, which can also be seen otherwise
        size_t all = 0;
        for (size_t i = 0; i < count; ++i)
        {
            const std::string path = PathAt(static_cast<uint32_t>(paths[i]));
            Fields fields;
            for (size_t at = static_cast<uint32_t>(sets[i]); at < m_sets.size() && m_sets[at] != -1; ++at)
            {
                const auto field = static_cast<uint32_t>(m_sets[at]);
                constexpr size_t kMostFields = 30'000'000;
                Require(field < m_fields.size() && ++all < kMostFields);
                fields.push_back(m_fields[field]);
            }
            // The names of variants can have a dot as well.
            const size_t choice = path.rfind('}');
            const size_t dot = path.find('.', choice != path.npos ? choice : 0);
            if (dot == path.npos)
            {
                m_things[path] = std::move(fields);
            }
            else
            {
                m_properties[path.substr(0, dot)].emplace_back(path.substr(dot + 1), std::move(fields));
            }
        }
        for (const Field& field : m_things["/"])
        {
            const Value value(field.value);
            if (field.name == "upAxis" && value.kind == Kind::Token)
            {
                m_isThirdUp = TokenAt(static_cast<size_t>(value.payload)) == "Z";
            }
            else if (field.name == "defaultPrim" && value.kind == Kind::Token)
            {
                m_main = TokenAt(static_cast<size_t>(value.payload));
            }
            else if (field.name == "subLayers" && value.kind == Kind::StringVector)
            {
                place = static_cast<size_t>(value.payload);
                for (uint64_t left = Take<uint64_t>(place); left > 0; --left)
                {
                    m_others.emplace_back(StringAt(Take<uint32_t>(place)));
                }
            }
        }
        Fill(m_root, "/", 0);
    }

    // Reads what is said there about a thing. Something else may already have said more about it.
    void Fill(Thing& thing, const std::string& source, int depth)
    {
        // Everything is there once, but others can refer to something that is not there.
        Require(depth < kDeepest && ++m_filled < 2 * m_things.size() + 1000);
        std::vector<std::string_view> children;
        std::map<std::string, std::string_view, std::less<>> choices;
        bool isOff = false;
        const auto own = m_things.find(source);
        for (const Field& field : own != m_things.end() ? own->second : Fields())
        {
            const Value value(field.value);
            auto place = static_cast<size_t>(value.payload);
            if (field.name == "typeName" && value.kind == Kind::Token && thing.kind.empty())
            {
                thing.kind = TokenAt(static_cast<size_t>(value.payload));
            }
            else if (field.name == "specifier" && value.kind == Kind::Specifier)
            {
                thing.isThere = thing.isThere || value.payload == 0;
            }
            else if (field.name == "active" && value.kind == Kind::Bool)
            {
                isOff = value.payload == 0;
            }
            else if (field.name == "primChildren" && value.kind == Kind::TokenVector)
            {
                for (uint64_t left = Take<uint64_t>(place); left > 0; --left)
                {
                    children.push_back(TokenAt(Take<uint32_t>(place)));
                }
            }
            else if (field.name == "variantSelection" && value.kind == Kind::Choices)
            {
                for (uint64_t left = Take<uint64_t>(place); left > 0; --left)
                {
                    const std::string_view set = StringAt(Take<uint32_t>(place));
                    choices[std::string(set)] = StringAt(Take<uint32_t>(place));
                }
            }
            else if ((field.name == "references" && value.kind == Kind::ReferenceList && FindItems(value, place) > 0) ||
                     (field.name == "payload" && value.kind == Kind::PayloadList && FindItems(value, place) > 0) ||
                     (field.name == "payload" && value.kind == Kind::Payload))
            {
                const auto file = Take<uint32_t>(place);
                thing.references.push_back({std::string(StringAt(file)), PathAt(Take<uint32_t>(place))});
            }
        }
        ReadProperties(thing, source);
        const std::string beginning = source == "/" ? source : source + "/";
        const auto before = static_cast<ptrdiff_t>(thing.things.size());
        for (const std::string_view child : children)
        {
            // A variant can say more about something that is already there.
            const auto end = thing.things.begin() + before;
            const auto known = std::ranges::find(thing.things.begin(), end, child, &Thing::name);
            const bool isNew = known == end;
            Thing& next = isNew ? thing.things.emplace_back() : *known;
            if (isNew)
            {
                next.name = child;
                next.path = thing.path + "/" + std::string(child);
                next.isThere = false;
            }
            Fill(next, beginning + std::string(child), depth + 1);
        }
        for (const std::string& variant : FindVariants(beginning, choices))
        {
            Fill(thing, variant, depth + 1);
        }
        thing.isThere = thing.isThere && !isOff;
    }

    // Of every set of variants, the one that somebody has chosen, or the first one
    std::vector<std::string> FindVariants(const std::string& beginning,
                                          const std::map<std::string, std::string_view, std::less<>>& choices) const
    {
        std::vector<std::string> variants;
        std::string_view last;
        const std::string sign = beginning + "{";
        for (auto each = m_things.lower_bound(sign); each != m_things.end() && each->first.starts_with(sign); ++each)
        {
            const std::string_view rest = std::string_view(each->first).substr(sign.size());
            const std::string_view set = rest.substr(0, rest.find('='));
            const std::string_view name = rest.substr(std::min(set.size() + 1, rest.size()));
            const auto choice = choices.find(set);
            const bool isMeant = choice == choices.end() || name.substr(0, name.size() - 1) == choice->second;
            if (name.size() > 1 && name.find('}') == name.size() - 1 && isMeant && set != last)
            {
                variants.push_back(each->first);
                last = set;
            }
        }
        return variants;
    }

    void ReadProperties(Thing& thing, const std::string& source)
    {
        const auto found = m_properties.find(source);
        for (const auto& [name, fields] : found != m_properties.end() ? found->second : Properties())
        {
            Property property;
            Property film;
            for (const Field& field : fields)
            {
                const Value value(field.value);
                if (field.name == "default")
                {
                    property.value = field.value;
                    property.hasValue = true;
                }
                else if (field.name == "timeSamples" && value.kind == Kind::TimeSamples)
                {
                    film.value = FindFirstValue(value);
                    film.hasValue = film.value != 0;
                    film.isFilm = true;
                }
                else if (field.name == "interpolation" && value.kind == Kind::Token)
                {
                    property.order = TokenAt(static_cast<size_t>(value.payload));
                }
                else if ((field.name == "connectionPaths" || field.name == "targetPaths") &&
                         value.kind == Kind::PathList)
                {
                    size_t place = 0;
                    for (uint64_t left = FindItems(value, place); left > 0; --left)
                    {
                        std::string target = PathAt(Take<uint32_t>(place));
                        property.target.empty() ? property.target = std::move(target)
                                                : property.others.emplace_back(std::move(target));
                    }
                }
            }
            // The thing only refers to the name.
            Property& known = thing.properties[*m_names.insert(name).first];
            Add(known, std::move(property));
            Add(known, std::move(film));
        }
    }

    const std::span<const uint8_t> m_data;
    int m_version = 0;
    std::vector<uint8_t> m_text;
    std::vector<std::string_view> m_tokens;
    std::vector<uint32_t> m_strings; // their numbers among the tokens
    std::vector<Field> m_fields;
    std::vector<int32_t> m_sets; // of numbers of fields, with -1 behind each
    std::vector<std::string> m_paths;
    std::map<std::string, Fields> m_things; // what is said at a path
    std::map<std::string, Properties> m_properties;
    std::set<std::string> m_names; // of properties
    size_t m_filled = 0;           // things, or parts of them
};

} // namespace

void UsdLayer::Add(Property& property, Property&& more)
{
    std::string target = std::move(property.target.empty() ? more.target : property.target);
    std::vector<std::string> others = std::move(property.others.empty() ? more.others : property.others);
    const std::string_view order = property.order.empty() ? more.order : property.order;
    // What something is as time goes on counts more than what it is otherwise.
    if (more.hasValue && (!property.hasValue || (more.isFilm && !property.isFilm)))
    {
        property = std::move(more);
    }
    property.target = std::move(target);
    property.others = std::move(others);
    property.order = order;
}

const UsdLayer::Property* UsdLayer::Thing::Find(std::string_view property) const
{
    const auto found = properties.find(property);
    return found != properties.end() ? &found->second : nullptr;
}

const UsdLayer::Thing* UsdLayer::Find(std::string_view path) const
{
    const Thing* thing = &m_root;
    while (thing && !path.empty())
    {
        path.remove_prefix(path.starts_with('/') ? 1 : 0);
        const std::string_view name = path.substr(0, path.find('/'));
        path.remove_prefix(name.size());
        const auto found = std::ranges::find(thing->things, name, &Thing::name);
        thing = found != thing->things.end() ? &*found : nullptr;
    }
    return thing;
}

std::unique_ptr<UsdLayer> UsdLayer::Open(std::span<const uint8_t> file)
{
    const std::string_view text = ToText(file);
    if (text.starts_with(CrateLayer::kMark))
    {
        return std::make_unique<CrateLayer>(file);
    }
    return text.starts_with("#usda"sv) ? std::make_unique<TextLayer>(text) : nullptr;
}

} // namespace lc
