#include "pch.h"

#include "image/cloud_file.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <map>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Bytes = std::vector<uint8_t>;
using Color = Model::Color;
using Point = Model::Point;

constexpr size_t kMostPoints = 6'000'000; // If there are more, only some of them are taken.

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

template <typename Number>
Number At(std::span<const uint8_t> data, size_t place)
{
    Number number{};
    Require(place <= data.size() && sizeof(number) <= data.size() - place);
    memcpy(&number, &data[place], sizeof(number));
    return number;
}

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

Bytes Read(AVIOContext* file, int64_t place, int64_t length)
{
    const int64_t size = avio_size(file);
    Require(place >= 0 && length >= 0 && place <= size && length <= INT_MAX);
    Bytes data(static_cast<size_t>(std::min(length, size - place)));
    Require(avio_seek(file, place, SEEK_SET) >= 0);
    const int read = avio_read(file, data.data(), static_cast<int>(data.size()));
    data.resize(static_cast<size_t>(std::max(read, 0)));
    return data;
}

// Places on a map have so many digits that only the differences to the first one are kept.
class Cloud
{
public:
    void Add(const std::array<double, 3>& place, const Color& color)
    {
        if (!std::ranges::all_of(place, [](double number) { return std::abs(number) < 1e12; }))
        {
            return;
        }
        m_first = m_model.triangles.empty() ? place : m_first;
        const Point point = {static_cast<float>(place[0] - m_first[0]), static_cast<float>(place[1] - m_first[1]),
                             static_cast<float>(place[2] - m_first[2])};
        m_model.triangles.push_back({{point, point, point}, color});
    }

    Model Finish(Model::Up up) &&
    {
        Require(!m_model.triangles.empty());
        m_model.isCloud = true;
        m_model.up = up;
        return std::move(m_model);
    }

private:
    std::array<double, 3> m_first{};
    Model m_model;
};

// --- .las ------------------------------------------------------------------------------------------------------------

// Programs that work with such scans sort the points: which of them are the ground, plants, buildings or water.
std::optional<Color> ColorOfClass(int kind) noexcept
{
    switch (kind)
    {
    case 2:
        return Color{176, 150, 118};
    case 3:
        return Color{150, 180, 100};
    case 4:
        return Color{112, 160, 82};
    case 5:
        return Color{74, 134, 66};
    case 6:
        return Color{200, 104, 86};
    case 9:
        return Color{92, 142, 204};
    default:
        return std::nullopt;
    }
}

Model ReadLas(AVIOContext* file)
{
    const Bytes header = Read(file, 0, 375);
    const auto version = At<uint8_t>(header, 25);
    const auto begin = int64_t{At<uint32_t>(header, 96)};
    const int format = At<uint8_t>(header, 104);
    const auto size = size_t{At<uint16_t>(header, 105)};
    uint64_t count = At<uint32_t>(header, 107);
    count = count == 0 && version >= 4 && header.size() >= 255 ? At<uint64_t>(header, 247) : count;
    constexpr std::array<int, 11> kColors = {0, 0, 20, 28, 0, 28, 0, 30, 30, 0, 30};            // where they are, or 0
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, format >= static_cast<int>(kColors.size())); // It is packed.
    Require(size >= 20 && count > 0);
    std::array<double, 3> scales{};
    std::array<double, 3> places{};
    for (size_t axis = 0; axis < 3; ++axis)
    {
        scales[axis] = At<double>(header, 131 + 8 * axis);
        places[axis] = At<double>(header, 155 + 8 * axis);
    }
    count = std::min<uint64_t>(count, static_cast<uint64_t>(std::max<int64_t>(avio_size(file) - begin, 0)) / size);
    const auto color = static_cast<size_t>(kColors[static_cast<size_t>(format)]);
    const size_t kind = format < 6 ? 15 : 16;
    const uint64_t step = 1 + count / kMostPoints;
    struct Item
    {
        std::array<double, 3> place{};
        std::array<uint16_t, 3> color{};
        uint8_t kind = 0;
    };
    std::vector<Item> items;
    items.reserve(static_cast<size_t>(count / step + 1));
    constexpr uint64_t kTogether = 65536;
    for (uint64_t first = 0; first < count; first += kTogether)
    {
        const uint64_t part = std::min(kTogether, count - first);
        const Bytes data = Read(file, begin + static_cast<int64_t>(first * size), static_cast<int64_t>(part * size));
        for (uint64_t i = (step - first % step) % step; i < part; i += step)
        {
            const size_t place = static_cast<size_t>(i) * size;
            if (place + size > data.size())
            {
                break;
            }
            Item item;
            for (size_t axis = 0; axis < 3; ++axis)
            {
                item.place[axis] = At<int32_t>(data, place + 4 * axis) * scales[axis] + places[axis];
                item.color[axis] =
                    color > 0 && color + 6 <= size ? At<uint16_t>(data, place + color + 2 * axis) : uint16_t{0};
            }
            item.kind = static_cast<uint8_t>(data[place + kind] & (format < 6 ? 31 : 255));
            items.push_back(item);
        }
    }
    uint16_t brightest = 0;
    size_t sorted = 0;
    for (const Item& item : items)
    {
        brightest = std::max(brightest, std::ranges::max(item.color));
        sorted += ColorOfClass(item.kind) ? 1 : 0;
    }
    // Some programs write colours with 8 bits where there should be 16.
    const int shift = brightest > 255 ? 8 : 0;
    const bool isSorted = 2 * sorted > items.size();
    Cloud cloud;
    for (const Item& item : items)
    {
        const Color own = {static_cast<uint8_t>(item.color[0] >> shift), static_cast<uint8_t>(item.color[1] >> shift),
                           static_cast<uint8_t>(item.color[2] >> shift)};
        cloud.Add(item.place, brightest > 0 ? own
                              : isSorted    ? ColorOfClass(item.kind).value_or(Color{170, 170, 170})
                                            : Model::kPlastic);
    }
    return std::move(cloud).Finish(Model::Up::Third);
}

// --- .pcd ------------------------------------------------------------------------------------------------------------

std::string_view TakeWord(std::string_view& text) noexcept
{
    constexpr std::string_view kSpaces = " \t\r\n,;";
    text.remove_prefix(std::min(text.find_first_not_of(kSpaces), text.size()));
    const std::string_view word = text.substr(0, text.find_first_of(kSpaces));
    text.remove_prefix(word.size());
    return word;
}

template <typename Number>
Number ToNumber(std::string_view word) noexcept
{
    Number number{};
    word.remove_prefix(word.starts_with('+') ? 1 : 0);
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), number);
    return error == std::errc() ? number : Number{};
}

std::string_view TakeLine(std::string_view& text) noexcept
{
    const std::string_view line = text.substr(0, text.find('\n'));
    text.remove_prefix(std::min(line.size() + 1, text.size()));
    return line;
}

// What was there before is not written again. This is the format LZF.
Bytes UnpackPcd(std::span<const uint8_t> packed, size_t size)
{
    Bytes data;
    data.reserve(size);
    for (size_t place = 0; place < packed.size() && data.size() < size;)
    {
        const size_t control = packed[place++];
        if (control < 32)
        {
            Require(control < packed.size() - place);
            data.insert(data.end(), &packed[place], &packed[place] + control + 1);
            place += control + 1;
            continue;
        }
        size_t length = control >> 5;
        Require(place + (length == 7 ? 2 : 1) <= packed.size());
        length += length == 7 ? packed[place++] : 0;
        const size_t distance = (control & 31) << 8 | packed[place++];
        Require(distance < data.size());
        for (size_t i = 0; i < length + 2; ++i)
        {
            data.push_back(data[data.size() - distance - 1]);
        }
    }
    Require(data.size() >= size);
    return data;
}

Model ReadPcd(const Bytes& file)
{
    struct Field
    {
        std::string_view name;
        size_t size = 4;
        size_t count = 1;
        char type = 'F';
        size_t place = 0; // in a point
    };
    std::vector<Field> fields;
    size_t count = 0;
    std::string_view kind;
    std::string_view text = ToText(file);
    while (kind.empty())
    {
        Require(!text.empty());
        std::string_view line = TakeLine(text);
        const std::string_view first = TakeWord(line);
        size_t index = 0;
        for (std::string_view word = TakeWord(line); !word.empty(); word = TakeWord(line), ++index)
        {
            if (first == "FIELDS"sv)
            {
                fields.push_back({.name = word});
            }
            else if (index < fields.size() && first == "SIZE"sv)
            {
                fields[index].size = ToNumber<size_t>(word);
            }
            else if (index < fields.size() && first == "TYPE"sv)
            {
                fields[index].type = word[0];
            }
            else if (index < fields.size() && first == "COUNT"sv)
            {
                fields[index].count = ToNumber<size_t>(word);
            }
            else if (first == "POINTS"sv)
            {
                count = ToNumber<size_t>(word);
            }
            else if (first == "DATA"sv)
            {
                kind = word;
            }
        }
    }
    size_t size = 0;
    for (Field& field : fields)
    {
        Require(field.size <= 8 && field.count <= 65536);
        field.place = size;
        size += field.size * field.count;
    }
    // Some programs write the names with large letters.
    const auto find = [&](std::string_view name) {
        const auto found = std::ranges::find_if(fields, [&](const Field& field) {
            return field.name.size() == name.size() && _strnicmp(field.name.data(), name.data(), name.size()) == 0;
        });
        return found != fields.end() && (found->size == 4 || found->size == 8) ? &*found : nullptr;
    };
    const std::array<const Field*, 3> places = {find("x"), find("y"), find("z")};
    const Field* const color = find("rgb") ? find("rgb") : find("rgba");
    Require(places[0] && places[1] && places[2] && size > 0 && count > 0);
    const size_t step = 1 + count / kMostPoints;
    Cloud cloud;
    const auto add = [&](const std::array<double, 3>& place, std::optional<uint32_t> bits) {
        const uint32_t own = bits.value_or(0);
        cloud.Add(place, bits ? Color{static_cast<uint8_t>(own >> 16), static_cast<uint8_t>(own >> 8),
                                      static_cast<uint8_t>(own)}
                              : Model::kPlastic);
    };
    if (kind == "ascii"sv)
    {
        for (size_t i = 0; !text.empty() && i < count; ++i)
        {
            std::string_view line = TakeLine(text);
            std::array<double, 3> place = {NAN, NAN, NAN};
            std::optional<uint32_t> bits;
            for (const Field& field : fields)
            {
                for (size_t j = 0; j < field.count; ++j)
                {
                    const std::string_view word = TakeWord(line);
                    for (size_t axis = 0; axis < 3 && j == 0; ++axis)
                    {
                        place[axis] = &field == places[axis] && !word.empty() ? ToNumber<double>(word) : place[axis];
                    }
                    if (&field == color && j == 0)
                    {
                        // The same bits are written as another kind of number.
                        bits = field.type == 'F' ? std::bit_cast<uint32_t>(ToNumber<float>(word))
                                                 : ToNumber<uint32_t>(word);
                    }
                }
            }
            if (i % step == 0)
            {
                add(place, bits);
            }
        }
        return std::move(cloud).Finish(Model::Up::MaybeThird);
    }
    const bool isPacked = kind == "binary_compressed"sv;
    Require(isPacked || kind == "binary"sv);
    std::span<const uint8_t> data(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    Bytes unpacked;
    if (isPacked)
    {
        const auto length = size_t{At<uint32_t>(data, 0)};
        const auto whole = size_t{At<uint32_t>(data, 4)};
        constexpr size_t kLargest = 1024 * 1024 * 1024;
        Require(length <= data.size() - 8 && whole <= kLargest);
        unpacked = UnpackPcd(data.subspan(8, length), whole);
        data = unpacked;
    }
    count = std::min(count, data.size() / size);
    // In packed ones, all numbers of one kind are together.
    const auto placeOf = [&](const Field& field, size_t index) {
        return isPacked ? field.place * count + index * field.size * field.count : index * size + field.place;
    };
    for (size_t i = 0; i < count; i += step)
    {
        std::array<double, 3> place{};
        for (size_t axis = 0; axis < 3; ++axis)
        {
            const size_t at = placeOf(*places[axis], i);
            place[axis] = places[axis]->size == 4 ? double{At<float>(data, at)} : At<double>(data, at);
        }
        add(place, color ? std::optional(At<uint32_t>(data, placeOf(*color, i))) : std::nullopt);
    }
    return std::move(cloud).Finish(Model::Up::MaybeThird);
}

// --- Texts -----------------------------------------------------------------------------------------------------------

// Nobody says what is in a line. The first three numbers are the place, and three whole ones at its end are a colour.
std::optional<Model> ReadLines(const Bytes& file)
{
    const auto numbersIn = [](std::string_view line) {
        std::vector<double> numbers;
        for (std::string_view word = TakeWord(line); !word.empty() && numbers.size() < 16; word = TakeWord(line))
        {
            double number = 0;
            word.remove_prefix(word.starts_with('+') ? 1 : 0);
            const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), number);
            if (error != std::errc() || end != word.data() + word.size())
            {
                return std::vector<double>();
            }
            numbers.push_back(number);
        }
        return numbers;
    };
    const auto isColor = [](double number) { return number >= 0 && number <= 255 && number == std::floor(number); };
    // What most of the first lines look like
    std::string_view text = ToText(file);
    std::map<size_t, int> sizes;
    int colored = 0;
    double brightest = 0;
    for (int i = 0; i < 200 && !text.empty(); ++i)
    {
        const std::vector<double> numbers = numbersIn(TakeLine(text));
        ++sizes[numbers.size()];
        if (numbers.size() >= 6)
        {
            const std::span<const double> last = std::span(numbers).last(3);
            colored += std::ranges::all_of(last, isColor) ? 1 : 0;
            brightest = std::max(brightest, std::ranges::max(last));
        }
    }
    const auto usual = std::ranges::max_element(sizes, {}, &std::pair<const size_t, int>::second);
    if (usual == sizes.end() || usual->first < 3 || usual->second < 3)
    {
        return std::nullopt;
    }
    const bool hasColors = usual->first >= 6 && colored >= usual->second * 9 / 10 && brightest > 1;
    text = ToText(file);
    const size_t step = 1 + static_cast<size_t>(std::ranges::count(text, '\n')) / kMostPoints;
    Cloud cloud;
    for (size_t i = 0; !text.empty(); ++i)
    {
        const std::string_view line = TakeLine(text);
        const std::vector<double> numbers = i % step == 0 ? numbersIn(line) : std::vector<double>();
        if (numbers.size() == usual->first)
        {
            const std::span<const double> last = std::span(numbers).last(3);
            cloud.Add({numbers[0], numbers[1], numbers[2]},
                      hasColors ? Color{static_cast<uint8_t>(last[0]), static_cast<uint8_t>(last[1]),
                                        static_cast<uint8_t>(last[2])}
                                : Model::kPlastic);
        }
    }
    return std::move(cloud).Finish(Model::Up::MaybeThird);
}

} // namespace

std::optional<Model> ReadCloud(InputStream& input, const wchar_t* name)
{
    AVIOContext* const file = input.Context();
    const auto readAll = [&] {
        constexpr int64_t kLargest = 512 * 1024 * 1024;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), avio_size(file) > kLargest);
        return Read(file, 0, kLargest);
    };
    const Bytes beginning = Read(file, 0, 256);
    const std::string_view text = ToText(beginning);
    if (text.starts_with("LASF"sv))
    {
        return ReadLas(file);
    }
    if (text.find(".PCD v"sv) < 8 || (text.starts_with("VERSION"sv) && text.find("\nFIELDS"sv) < 40))
    {
        return ReadPcd(readAll());
    }
    const wchar_t* const ending = name ? wcsrchr(name, L'.') : nullptr;
    const bool isText = ending && (_wcsicmp(ending, L".xyz") == 0 || _wcsicmp(ending, L".pts") == 0);
    return isText ? ReadLines(readAll()) : std::nullopt;
}

} // namespace lc
