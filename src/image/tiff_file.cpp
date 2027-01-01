#include "pch.h"

#include "image/tiff_file.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include <wincodec.h>

namespace lc
{
namespace
{

// Apple stores maps of the brightness with 3 MiB. Everything that is longer than this belongs to a damaged file.
constexpr uint64_t kLongestValue = 16 * 1024 * 1024;

constexpr size_t kEntrySize = 12;

enum TiffType : uint16_t
{
    kText = 2,
    kShort = 3,
    kLong = 4,
    kSignedByte = 6,
    kSignedShort = 8,
    kSignedLong = 9,
    kSignedRatio = 10,
    kUnsignedRatio = 5,
    kFloat = 11,
    kDouble = 12,
};

size_t SizeOf(uint16_t type) noexcept
{
    constexpr size_t kSizes[] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4};
    return type < std::size(kSizes) ? kSizes[type] : 0;
}

} // namespace

const TiffEntry* TiffDirectory::Find(uint16_t tag) const noexcept
{
    const auto found = std::ranges::find(entries, tag, &TiffEntry::tag);
    return found != entries.end() ? &*found : nullptr;
}

TiffFile::TiffFile(ReadFunction read) : m_read(std::move(read))
{
    std::array<uint8_t, 8> header{};
    m_read(0, header);
    m_isLittleEndian = header[0] == 'I';
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, header[0] != header[1] || (header[0] != 'I' && header[0] != 'M'));
    m_first = static_cast<uint32_t>(Decode(std::span(header).subspan(4)));
}

TiffFile::TiffFile(std::span<const uint8_t> data)
    : TiffFile([data](uint32_t place, std::span<uint8_t> target) {
          THROW_HR_IF(WINCODEC_ERR_BADIMAGE, place > data.size() || target.size() > data.size() - place);
          std::ranges::copy(data.subspan(place, target.size()), target.begin());
      })
{
}

uint64_t TiffFile::Decode(std::span<const uint8_t> bytes) const noexcept
{
    uint64_t number = 0;
    for (size_t i = 0; i < bytes.size(); ++i)
    {
        number = number << 8 | bytes[m_isLittleEndian ? bytes.size() - 1 - i : i];
    }
    return number;
}

TiffDirectory TiffFile::ReadDirectory(uint32_t place) const
{
    std::array<uint8_t, 2> length{};
    m_read(place, length);
    const size_t count = static_cast<size_t>(Decode(length));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, count == 0 || place > UINT32_MAX - 2 - count * kEntrySize - 4);
    std::vector<uint8_t> data(count * kEntrySize);
    m_read(place + 2, data);

    TiffDirectory directory;
    directory.entries.reserve(count);
    for (size_t i = 0; i < count; ++i)
    {
        const auto entry = std::span<const uint8_t>(data).subspan(i * kEntrySize, kEntrySize);
        directory.entries.push_back({
            .tag = static_cast<uint16_t>(Decode(entry.first(2))),
            .type = static_cast<uint16_t>(Decode(entry.subspan(2, 2))),
            .count = static_cast<uint32_t>(Decode(entry.subspan(4, 4))),
            .field = {entry[8], entry[9], entry[10], entry[11]},
        });
    }
    try
    {
        std::array<uint8_t, 4> next{};
        m_read(static_cast<uint32_t>(place + 2 + data.size()), next);
        directory.next = static_cast<uint32_t>(Decode(next));
    }
    CATCH_LOG(); // Some files end here.
    return directory;
}

std::vector<uint8_t> TiffFile::ReadBytes(const TiffEntry& entry) const
{
    const uint64_t size = uint64_t{entry.count} * SizeOf(entry.type);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size == 0 || size > kLongestValue);
    if (size <= entry.field.size())
    {
        return {entry.field.begin(), entry.field.begin() + static_cast<ptrdiff_t>(size)};
    }
    std::vector<uint8_t> value(static_cast<size_t>(size));
    m_read(PlaceOf(entry), value);
    return value;
}

double TiffFile::ToNumber(uint16_t type, std::span<const uint8_t> bytes) const noexcept
{
    const uint64_t number = Decode(bytes);
    switch (type)
    {
    case kUnsignedRatio:
    case kSignedRatio:
    {
        const uint64_t above = Decode(bytes.first(4));
        const uint64_t below = Decode(bytes.subspan(4));
        const bool isSigned = type == kSignedRatio;
        const double numerator = isSigned ? static_cast<int32_t>(above) : static_cast<double>(above);
        const double denominator = isSigned ? static_cast<int32_t>(below) : static_cast<double>(below);
        return denominator != 0 ? numerator / denominator : 0;
    }
    case kSignedByte:
        return static_cast<int8_t>(number);
    case kSignedShort:
        return static_cast<int16_t>(number);
    case kSignedLong:
        return static_cast<int32_t>(number);
    case kFloat:
        return std::bit_cast<float>(static_cast<uint32_t>(number));
    case kDouble:
        return std::bit_cast<double>(number);
    default:
        return static_cast<double>(number);
    }
}

std::vector<double> TiffFile::ReadNumbers(const TiffDirectory& directory, uint16_t tag) const
{
    const TiffEntry* entry = directory.Find(tag);
    if (!entry || entry->count == 0)
    {
        return {};
    }
    const std::vector<uint8_t> bytes = ReadBytes(*entry);
    const size_t size = SizeOf(entry->type);
    std::vector<double> numbers(bytes.size() / size);
    for (size_t i = 0; i < numbers.size(); ++i)
    {
        const double number = ToNumber(entry->type, std::span(bytes).subspan(i * size, size));
        numbers[i] = std::isfinite(number) ? number : 0;
    }
    return numbers;
}

std::optional<double> TiffFile::ReadNumber(const TiffDirectory& directory, uint16_t tag) const
{
    const std::vector<double> numbers = ReadNumbers(directory, tag);
    return numbers.empty() ? std::nullopt : std::optional(numbers.front());
}

std::vector<uint32_t> TiffFile::ReadWholeNumbers(const TiffDirectory& directory, uint16_t tag) const
{
    const std::vector<double> numbers = ReadNumbers(directory, tag);
    std::vector<uint32_t> whole(numbers.size());
    std::ranges::transform(numbers, whole.begin(), [](double number) {
        return number > 0 ? static_cast<uint32_t>(std::min(number, double{UINT32_MAX})) : 0;
    });
    return whole;
}

int TiffFile::ReadWholeNumber(const TiffDirectory& directory, uint16_t tag, int otherwise) const
{
    const std::vector<uint32_t> numbers = ReadWholeNumbers(directory, tag);
    return numbers.empty() ? otherwise : static_cast<int>(std::min(numbers.front(), uint32_t{INT_MAX}));
}

std::vector<TiffValue> TiffFile::ReadValues(std::span<const TiffEntry> entries) const
{
    std::vector<TiffValue> values;
    for (const TiffEntry& entry : entries)
    {
        try
        {
            values.push_back({entry.tag, entry.type, entry.count, ReadBytes(entry)});
        }
        CATCH_LOG();
    }
    return values;
}

TiffWriter::TiffWriter(bool isLittleEndian) : m_isLittleEndian(isLittleEndian)
{
    m_data.assign(2, static_cast<uint8_t>(isLittleEndian ? 'I' : 'M'));
    Append(42, 2);
    Append(0, 4); // where the first directory will be
}

void TiffWriter::Append(uint64_t number, size_t size)
{
    m_data.resize(m_data.size() + size);
    Store(m_data.size() - size, number, size);
}

void TiffWriter::Store(size_t place, uint64_t number, size_t size) noexcept
{
    for (size_t i = 0; i < size; ++i)
    {
        m_data[place + i] = static_cast<uint8_t>(number >> 8 * (m_isLittleEndian ? i : size - 1 - i));
    }
}

TiffValue TiffWriter::Text(uint16_t tag, std::string_view text)
{
    TiffValue value{.tag = tag, .type = kText, .count = static_cast<uint32_t>(text.size() + 1)};
    value.bytes.assign(text.begin(), text.end());
    value.bytes.push_back(0);
    return value;
}

TiffValue TiffWriter::Short(uint16_t tag, uint16_t value) const
{
    const auto low = static_cast<uint8_t>(value);
    const auto high = static_cast<uint8_t>(value >> 8);
    return {.tag = tag,
            .type = kShort,
            .count = 1,
            .bytes = {m_isLittleEndian ? low : high, m_isLittleEndian ? high : low}};
}

TiffValue TiffWriter::Link(uint16_t tag, uint32_t place) const
{
    TiffWriter number(m_isLittleEndian);
    number.Append(place, sizeof(place));
    return {.tag = tag, .type = kLong, .count = 1, .bytes = {number.m_data.end() - sizeof(place), number.m_data.end()}};
}

uint32_t TiffWriter::AddDirectory(std::vector<TiffValue> values)
{
    constexpr size_t kFieldSize = 4;
    std::ranges::stable_sort(values, {}, &TiffValue::tag);
    const auto makeEven = [&] { m_data.resize((m_data.size() + 1) & ~size_t{1}); };
    makeEven();
    const size_t start = m_data.size();
    size_t end = start + 2 + values.size() * kEntrySize + 4;
    Append(values.size(), 2);
    for (const TiffValue& value : values)
    {
        Append(value.tag, 2);
        Append(value.type, 2);
        Append(value.count, 4);
        if (value.bytes.size() > kFieldSize)
        {
            Append(end, kFieldSize);
            end += (value.bytes.size() + 1) & ~size_t{1};
        }
        else
        {
            m_data.insert(m_data.end(), value.bytes.begin(), value.bytes.end());
            m_data.resize(m_data.size() + kFieldSize - value.bytes.size());
        }
    }
    Append(0, 4); // no other one follows
    for (const TiffValue& value : values)
    {
        if (value.bytes.size() > kFieldSize)
        {
            m_data.insert(m_data.end(), value.bytes.begin(), value.bytes.end());
            makeEven();
        }
    }
    return static_cast<uint32_t>(start);
}

std::vector<uint8_t> TiffWriter::Finish(uint32_t firstDirectory)
{
    Store(4, firstDirectory, 4);
    return std::move(m_data);
}

} // namespace lc
