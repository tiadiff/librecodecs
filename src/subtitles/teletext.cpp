#include "pch.h"

#include "subtitles/teletext.h"
#include "subtitles/teletext_characters.h"

#include <bit>

namespace lc
{
namespace
{

constexpr int kSpecial = -1; // instead of an accent

uint8_t Reverse(uint8_t byte) noexcept
{
    uint8_t result = 0;
    for (int bit = 0; bit < 8; ++bit)
    {
        result |= (byte >> bit & 1) << (7 - bit);
    }
    return result;
}

// Four bits that are sent together with four others, so that one mistake can be repaired. Nothing when there are more.
std::optional<int> ReadFourBits(uint8_t byte) noexcept
{
    constexpr uint8_t kCodes[] = {0x15, 0x02, 0x49, 0x5e, 0x64, 0x73, 0x38, 0x2f,
                                  0xd0, 0xc7, 0x8c, 0x9b, 0xa1, 0xb6, 0xfd, 0xea};
    const auto* code = std::ranges::find_if(
        kCodes, [&](uint8_t each) { return std::popcount(static_cast<uint8_t>(each ^ byte)) < 2; });
    return code != std::end(kCodes) ? std::optional(static_cast<int>(code - kCodes)) : std::nullopt;
}

// The same for 18 bits with six others.
std::optional<uint32_t> ReadEighteenBits(const uint8_t* bytes) noexcept
{
    uint32_t value = bytes[0] | bytes[1] << 8 | bytes[2] << 16;
    // Each of these groups has an odd number of bits that are set. Together they tell the place of a wrong one.
    constexpr uint32_t kGroups[] = {0x555555, 0x666666, 0x787878, 0x007f80, 0x7f8000};
    int place = 0;
    for (int group = 0; group < 5; ++group)
    {
        place |= std::popcount(value & kGroups[group]) % 2 == 0 ? 1 << group : 0;
    }
    const bool isOdd = std::popcount(value) % 2 != 0;
    if (place > 23 || (isOdd && place != 0))
    {
        return std::nullopt;
    }
    value ^= !isOdd && place > 0 ? 1u << (place - 1) : 0;
    return (value >> 2 & 0x1) | (value >> 3 & 0xe) | (value >> 4 & 0x7f0) | (value >> 5 & 0x3f800);
}

struct Address
{
    int magazine = 0; // the first digit of the number of a page
    int row = 0;
};

std::optional<Address> ReadAddress(const TeletextPage::Packet& packet) noexcept
{
    const auto low = ReadFourBits(packet[0]);
    const auto high = ReadFourBits(packet[1]);
    if (!low || !high)
    {
        return std::nullopt;
    }
    const int address = *low | *high << 4;
    return Address{(address & 7) == 0 ? 8 : address & 7, address >> 3};
}

// The triplets of 18 bits in a packet, without the ones that are damaged.
std::array<std::optional<uint32_t>, 13> ReadTriplets(const TeletextPage::Packet& packet) noexcept
{
    std::array<std::optional<uint32_t>, 13> triplets;
    for (size_t i = 0; i < triplets.size(); ++i)
    {
        triplets[i] = ReadEighteenBits(&packet[3 + 3 * i]);
    }
    return triplets;
}

// Which of two colours is brighter in front of a dark film. Many stations write in black on something bright.
uint8_t BrighterOne(uint8_t first, uint8_t second) noexcept
{
    constexpr int kBrightness[] = {0, 3, 6, 9, 1, 4, 7, 10};
    return kBrightness[first] >= kBrightness[second] ? first : second;
}

} // namespace

struct TeletextPage::Header
{
    int magazine = 0;
    int number = 0; // the other digits
    bool erases = false;
    bool hasSubtitles = false;
    bool isHidden = false;
    bool isSerial = false; // it ends all pages before, and not only the one from the same magazine
    int option = 0;
};

std::vector<TeletextPage::Packet> TeletextPage::Split(std::span<const uint8_t> data)
{
    constexpr uint8_t kText = 0x02;
    constexpr uint8_t kSubtitles = 0x03;
    constexpr size_t kUnitHeaderSize = 2;
    constexpr size_t kUnitSize = 2 + std::tuple_size_v<Packet>; // the first two are for receivers with a picture tube
    std::vector<Packet> packets;
    data = data.subspan(std::min<size_t>(1, data.size())); // which kind of data this is
    while (data.size() >= kUnitHeaderSize)
    {
        const uint8_t kind = data[0];
        const size_t size = data[1];
        data = data.subspan(kUnitHeaderSize);
        if (size > data.size())
        {
            break;
        }
        if ((kind == kText || kind == kSubtitles) && size == kUnitSize)
        {
            std::ranges::transform(data.subspan(2, std::tuple_size_v<Packet>), packets.emplace_back().begin(), Reverse);
        }
        data = data.subspan(size);
    }
    return packets;
}

TeletextPage::TeletextPage(int number, int firstAlphabet) noexcept : m_number(number), m_guessedAlphabet(firstAlphabet)
{
}

void TeletextPage::Clear() noexcept
{
    m_isReceiving = false;
    m_rows = {};
    m_additions.clear();
    m_alphabetOfPage.reset();
}

std::optional<TeletextPage::Header> TeletextPage::ReadHeader(const Packet& packet) noexcept
{
    const std::optional<Address> address = ReadAddress(packet);
    if (!address || address->row != 0)
    {
        return std::nullopt;
    }
    std::array<int, 8> parts{};
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const std::optional<int> part = ReadFourBits(packet[2 + i]);
        if (!part)
        {
            return std::nullopt;
        }
        parts[i] = *part;
    }
    return Header{
        .magazine = address->magazine,
        .number = parts[0] | parts[1] << 4,
        .erases = (parts[3] & 8) != 0,
        .hasSubtitles = (parts[5] & 8) != 0,
        .isHidden = (parts[6] & 8) != 0,
        .isSerial = (parts[7] & 1) != 0,
        .option = (parts[7] & 2) << 1 | (parts[7] & 4) >> 1 | parts[7] >> 3,
    };
}

std::optional<int> TeletextPage::SubtitlesIn(const Packet& packet) noexcept
{
    const std::optional<Header> header = ReadHeader(packet);
    return header && header->hasSubtitles ? std::optional(header->magazine << 8 | header->number) : std::nullopt;
}

bool TeletextPage::BeginsWith(const Packet& packet) const noexcept
{
    const std::optional<Header> header = ReadHeader(packet);
    return header && (header->magazine << 8 | header->number) == m_number;
}

bool TeletextPage::Read(const Packet& packet)
{
    constexpr int kAdditions = 26;
    constexpr int kPresentation = 28;
    constexpr int kPresentationOfMagazine = 29;
    const std::optional<Address> address = ReadAddress(packet);
    if (!address)
    {
        return false;
    }
    const bool isOurMagazine = address->magazine == m_number >> 8;
    if (address->row == 0)
    {
        if (const std::optional<Header> header = ReadHeader(packet))
        {
            ReadHeaderOfPage(*header);
        }
        else if (isOurMagazine)
        {
            Interrupt();
        }
        return m_isReceiving && isOurMagazine;
    }
    if (isOurMagazine && address->row == kPresentationOfMagazine)
    {
        ReadPresentation(packet, m_alphabetOfMagazine);
    }
    if (!isOurMagazine || !m_isReceiving)
    {
        return false;
    }
    if (address->row < kRows)
    {
        Row& row = m_rows[address->row];
        row.transmission = m_transmission;
        std::ranges::transform(std::span(packet).subspan<2>(), row.codes.begin(), [](uint8_t byte) {
            const bool isIntact = std::popcount(byte) % 2 != 0;
            return static_cast<uint8_t>(isIntact ? byte & 0x7f : ' ');
        });
    }
    else if (address->row == kAdditions)
    {
        ReadAdditions(packet);
    }
    else if (address->row == kPresentation)
    {
        ReadPresentation(packet, m_alphabetOfPage);
    }
    return true;
}

void TeletextPage::ReadHeaderOfPage(const Header& header)
{
    const bool isOurMagazine = header.magazine == m_number >> 8;
    if (!isOurMagazine && !header.isSerial)
    {
        return;
    }
    m_isReceiving = isOurMagazine && header.number == (m_number & 0xff);
    if (!m_isReceiving)
    {
        return;
    }
    if (header.erases)
    {
        Clear();
        m_isReceiving = true;
    }
    ++m_transmission;
    m_rowOfAdditions = 0;
    m_isHidden = header.isHidden;
    m_option = header.option;
}

// Letters that are not in the alphabet of the page come before the rows they belong to, together with their places.
void TeletextPage::ReadAdditions(const Packet& packet)
{
    for (const std::optional<uint32_t>& triplet : ReadTriplets(packet))
    {
        if (!triplet)
        {
            continue;
        }
        const int address = *triplet & 0x3f;
        const int mode = *triplet >> 6 & 0x1f;
        const auto code = static_cast<uint8_t>(*triplet >> 11);
        if (address >= kColumns)
        {
            constexpr int kEnd = 0x1f;
            constexpr int kPlace = 0x04;
            if (mode == kEnd)
            {
                return;
            }
            m_rowOfAdditions =
                mode == kPlace ? (address == kColumns ? kRows - 1 : address - kColumns) : m_rowOfAdditions;
            continue;
        }
        constexpr int kSpecialCharacter = 0x0f;
        if (mode >= kSpecialCharacter)
        {
            std::erase_if(m_additions,
                          [&](const Addition& each) { return each.row == m_rowOfAdditions && each.column == address; });
            const int accent = mode == kSpecialCharacter ? kSpecial : mode & 0x0f;
            m_additions.push_back({m_rowOfAdditions, address, accent, code, m_transmission});
        }
    }
}

void TeletextPage::ReadPresentation(const Packet& packet, std::optional<int>& firstAlphabet) const noexcept
{
    // Two of the packets with this number tell the alphabet.
    const std::optional<int> kind = ReadFourBits(packet[2]);
    const std::optional<uint32_t> triplet = ReadEighteenBits(&packet[3]);
    if (triplet && (kind == 0 || kind == 4))
    {
        firstAlphabet = static_cast<int>(*triplet >> 7 & 0x78);
    }
}

int TeletextPage::Alphabet() const noexcept
{
    return m_alphabetOfPage.value_or(m_alphabetOfMagazine.value_or(m_guessedAlphabet)) + m_option;
}

std::vector<TeletextLine> TeletextPage::Lines() const
{
    std::vector<TeletextLine> lines;
    if (m_isHidden || !IsKnownAlphabet(Alphabet()))
    {
        return lines;
    }
    for (int row = 1; row < kRows; ++row)
    {
        if (std::optional<TeletextLine> line = ReadLine(row))
        {
            lines.push_back(std::move(*line));
        }
        // Large letters cover the row below, whatever is in it.
        constexpr uint8_t kLarge[] = {0x0d, 0x0f};
        row += std::ranges::find_first_of(m_rows[row].codes, kLarge) != m_rows[row].codes.end() ? 1 : 0;
    }
    return lines;
}

// Everything that is not a letter changes how the next ones look.
std::optional<TeletextLine> TeletextPage::ReadLine(int row) const
{
    TeletextLine line{.row = row};
    uint8_t front = 7;
    uint8_t back = 0;
    bool isBoxed = false;
    bool isMosaic = false;
    bool isConcealed = false;
    for (int column = 0; column < kColumns; ++column)
    {
        const uint8_t code = m_rows[row].codes[column];
        const std::wstring character = CharacterAt(row, column, isMosaic);
        if (code < 0x20)
        {
            const bool isText = code > 0 && code < 0x08;
            const bool isPicture = code >= 0x10 && code < 0x18;
            if (isText || isPicture)
            {
                front = (code & 7) != 0 ? code & 7 : front; // older receivers do not know black
                isMosaic = isPicture;
                isConcealed = false;
            }
            isBoxed = code == 0x0b || (isBoxed && code != 0x0a);
            isConcealed = code == 0x18 || isConcealed;
            back = code == 0x1c ? 0 : code == 0x1d ? front : back;
        }
        if (!isBoxed || isConcealed || character == L" ")
        {
            continue;
        }
        const uint8_t color = BrighterOne(front, back);
        const bool isFirst = line.parts.empty();
        const bool isNewWord = !isFirst && column > line.end;
        line.column = isFirst ? column : line.column;
        line.end = column + 1;
        if (isFirst || line.parts.back().color != color)
        {
            line.parts.push_back({color, isNewWord ? L" " : L""});
        }
        else if (isNewWord)
        {
            line.parts.back().text += L' ';
        }
        line.parts.back().text += character;
    }
    return line.parts.empty() ? std::nullopt : std::optional(std::move(line));
}

std::wstring TeletextPage::CharacterAt(int row, int column, bool isMosaic) const
{
    const auto addition = std::ranges::find_if(m_additions, [&](const Addition& each) {
        return each.row == row && each.column == column && each.transmission >= m_rows[row].transmission;
    });
    if (addition != m_additions.end())
    {
        return addition->accent == kSpecial ? std::wstring(1, SpecialCharacter(Alphabet(), addition->code))
                                            : AccentedCharacter(Alphabet(), addition->code, addition->accent);
    }
    const uint8_t code = m_rows[row].codes[column];
    const bool isLetter = code >= 0x20 && (!isMosaic || (code & 0x60) == 0x40);
    return std::wstring(1, isLetter ? PageCharacter(Alphabet(), code) : L' ');
}

} // namespace lc
