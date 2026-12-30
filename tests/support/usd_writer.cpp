#include "pch.h"

#include "support/usd_writer.h"
#include "support/made_files.h"

#include <algorithm>

namespace lctest
{
namespace
{

enum Kind : int
{
    kInt = 3,
    kToken = 11,
    kPoint = 24,
    kPathList = 34,
    kTokenVector = 41,
    kSpecifier = 42,
    kChoices = 45,
    kTimeSamples = 46,
};

constexpr uint64_t kList = uint64_t{1} << 63;
constexpr uint64_t kInside = uint64_t{1} << 62;
constexpr uint64_t kPacked = uint64_t{1} << 61;

// The same as before is not written again. This is what the format LZ4 does.
std::string PackFast(const std::string& data)
{
    std::string packed(1, '\0'); // There is only one part.
    const auto addLength = [&](size_t length) {
        for (; length >= 255; length -= 255)
        {
            packed += '\xff';
        }
        packed += static_cast<char>(length);
    };
    const auto add = [&](const std::string& fresh, size_t distance, size_t length) {
        const size_t more = length > 0 ? length - 4 : 0;
        packed += static_cast<char>(std::min<size_t>(fresh.size(), 15) << 4 | std::min<size_t>(more, 15));
        if (fresh.size() >= 15)
        {
            addLength(fresh.size() - 15);
        }
        packed += fresh;
        if (length > 0)
        {
            packed += Bytes(static_cast<uint16_t>(distance));
        }
        if (more >= 15)
        {
            addLength(more - 15);
        }
    };
    size_t begin = 0;
    for (size_t place = 0; place < data.size();)
    {
        size_t longest = 0;
        size_t distance = 0;
        for (size_t before = 0; before < place; ++before)
        {
            size_t length = 0;
            while (place + length < data.size() && data[before + length] == data[place + length])
            {
                ++length;
            }
            distance = length > longest ? place - before : distance;
            longest = std::max(length, longest);
        }
        if (longest < 4)
        {
            ++place;
            continue;
        }
        add(data.substr(begin, place - begin), distance, longest);
        place += longest;
        begin = place;
    }
    add(data.substr(begin), 0, 0);
    return packed;
}

std::string WithLength(const std::string& packed)
{
    return Bytes(uint64_t{packed.size()}) + packed;
}

// Only the differences are written, and those that are small with fewer bytes.
std::string PackIntegers(const std::vector<int32_t>& numbers)
{
    constexpr int32_t kUsual = 1;
    std::string codes((numbers.size() * 2 + 7) / 8, '\0');
    std::string differences;
    int32_t last = 0;
    for (size_t i = 0; i < numbers.size(); ++i)
    {
        const int32_t difference = numbers[i] - last;
        last = numbers[i];
        const int code = difference == kUsual                             ? 0
                         : difference == static_cast<int8_t>(difference)  ? 1
                         : difference == static_cast<int16_t>(difference) ? 2
                                                                          : 3;
        codes[i / 4] = static_cast<char>(codes[i / 4] | code << (2 * (i % 4)));
        differences += code == 0 ? "" : Bytes(difference).substr(0, size_t{1} << (code - 1));
    }
    return WithLength(PackFast(Bytes(kUsual) + codes + differences));
}

std::string ParentOf(const std::string& path)
{
    const size_t sign = path.find_last_of("/.");
    return path == "/" ? "" : sign == 0 ? "/" : path.substr(0, sign);
}

} // namespace

uint32_t UsdWriter::FindWord(const std::string& word)
{
    const auto found = std::ranges::find(m_words, word);
    const auto index = static_cast<uint32_t>(found - m_words.begin());
    if (found == m_words.end())
    {
        m_words.push_back(word);
    }
    return index;
}

uint64_t UsdWriter::AddData(int kind, bool isList, const std::string& data, bool isPacked)
{
    const uint64_t place = m_data.size();
    m_data += data;
    return uint64_t{static_cast<unsigned>(kind)} << 48 | (isList ? kList : 0) | (isPacked ? kPacked : 0) | place;
}

uint64_t UsdWriter::AddWord(const std::string& word)
{
    return uint64_t{kToken} << 48 | kInside | FindWord(word);
}

uint64_t UsdWriter::AddWords(const std::vector<std::string>& words)
{
    std::string data = Bytes(uint64_t{words.size()});
    for (const std::string& word : words)
    {
        data += Bytes(FindWord(word));
    }
    return AddData(kToken, true, data);
}

uint64_t UsdWriter::AddChildren(const std::vector<std::string>& names)
{
    std::string data = Bytes(uint64_t{names.size()});
    for (const std::string& name : names)
    {
        data += Bytes(FindWord(name));
    }
    return AddData(kTokenVector, false, data);
}

uint64_t UsdWriter::AddFirstPath(const std::string& path)
{
    constexpr char kPutBefore = 0x20;
    const uint64_t value = AddData(kPathList, false, kPutBefore + Bytes(uint64_t{1}));
    m_paths.emplace_back(m_data.size(), path);
    m_data += Bytes(0u);
    return value;
}

// Texts are words as well, but another list says which ones. Here, it has all of them.
uint64_t UsdWriter::AddChoice(const std::string& set, const std::string& name)
{
    const std::string first = Bytes(FindWord(set));
    return AddData(kChoices, false, Bytes(uint64_t{1}) + first + Bytes(FindWord(name)));
}

uint64_t UsdWriter::AddPoints(const std::vector<float>& numbers)
{
    std::string data = Bytes(uint64_t{numbers.size() / 3});
    for (const float number : numbers)
    {
        data += Bytes(number);
    }
    return AddData(kPoint, true, data);
}

uint64_t UsdWriter::AddIntegers(const std::vector<int32_t>& numbers, bool isPacked)
{
    std::string data = Bytes(uint64_t{numbers.size()});
    for (const int32_t number : numbers)
    {
        data += isPacked ? "" : Bytes(number);
    }
    return AddData(kInt, true, isPacked ? data + PackIntegers(numbers) : data, isPacked);
}

uint64_t UsdWriter::AddFilm(const std::vector<uint64_t>& values)
{
    // In front of the times and of the values, there is how far away they are.
    std::string data = Bytes(uint64_t{8 + 24}) + std::string(24, '\x55') + Bytes(uint64_t{0}) + Bytes(uint64_t{8}) +
                       Bytes(uint64_t{values.size()});
    for (const uint64_t value : values)
    {
        data += Bytes(value);
    }
    return AddData(kTimeSamples, false, data);
}

uint64_t UsdWriter::IsThere()
{
    return uint64_t{kSpecifier} << 48 | kInside;
}

void UsdWriter::Add(const std::string& path, const Fields& fields)
{
    m_things.emplace_back(path, fields);
}

std::string UsdWriter::Finish()
{
    const auto count = static_cast<int32_t>(m_things.size());
    std::vector<int32_t> numbers; // of paths, which are the same as those of things
    std::vector<int32_t> names;
    std::vector<int32_t> jumps;
    std::vector<int32_t> fieldNames;
    std::string values;
    std::vector<int32_t> sets;
    std::vector<int32_t> begins;
    for (int32_t i = 0; i < count; ++i)
    {
        const auto& [path, fields] = m_things[static_cast<size_t>(i)];
        const std::string parent = ParentOf(path);
        const std::string name = path.substr(parent == "/" || path == "/" ? 1 : parent.size() + 1);
        const auto word = static_cast<int32_t>(FindWord(name));
        const auto parentAt = [&](int32_t index) { return ParentOf(m_things[static_cast<size_t>(index)].first); };
        int32_t next = i + 1;
        while (next < count && parentAt(next) != parent)
        {
            ++next;
        }
        const bool hasChild = i + 1 < count && parentAt(i + 1) == path;
        const bool hasNext = i > 0 && next < count;
        numbers.push_back(i);
        names.push_back(path[parent == "/" ? 0 : parent.size()] == '.' ? -word : word);
        jumps.push_back(hasChild && hasNext ? next - i : hasChild ? -1 : hasNext ? 0 : -2);
        begins.push_back(static_cast<int32_t>(sets.size()));
        for (const auto& [field, value] : fields)
        {
            sets.push_back(static_cast<int32_t>(fieldNames.size()));
            fieldNames.push_back(static_cast<int32_t>(FindWord(field)));
            values += Bytes(value);
        }
        sets.push_back(-1);
    }
    for (const auto& [place, path] : m_paths)
    {
        const auto found = std::ranges::find(m_things, path, &std::pair<std::string, Fields>::first);
        m_data.replace(place, 4, Bytes(static_cast<uint32_t>(found - m_things.begin())));
    }

    std::string words;
    std::string texts = Bytes(uint64_t{m_words.size()});
    for (size_t i = 0; i < m_words.size(); ++i)
    {
        words += m_words[i] + '\0';
        texts += Bytes(static_cast<uint32_t>(i));
    }
    const auto size = [](const auto& list) { return Bytes(uint64_t{list.size()}); };
    const std::vector<std::pair<std::string, std::string>> sections = {
        {"TOKENS", size(m_words) + size(words) + WithLength(PackFast(words))},
        {"STRINGS", texts},
        {"FIELDS", size(fieldNames) + PackIntegers(fieldNames) + WithLength(PackFast(values))},
        {"FIELDSETS", size(sets) + PackIntegers(sets)},
        {"PATHS", size(numbers) + size(numbers) + PackIntegers(numbers) + PackIntegers(names) + PackIntegers(jumps)},
        {"SPECS", size(numbers) + PackIntegers(numbers) + PackIntegers(begins) + PackIntegers(numbers)},
    };
    std::string table = Bytes(uint64_t{sections.size()});
    for (const auto& [name, data] : sections)
    {
        table += name + std::string(16 - name.size(), '\0') + Bytes(uint64_t{m_data.size()}) + size(data);
        m_data += data;
    }
    const std::string header = "PXR-USDC" + std::string("\0\x8\0\0\0\0\0\0", 8) + size(m_data);
    m_data.replace(0, header.size(), header);
    return m_data + table;
}

} // namespace lctest
