#pragma once

// Reads a page of teletext, in which many broadcasts in Europe have their subtitles. EN 300 472 describes how it is
// part of a broadcast, and EN 300 706 the pages.

namespace lc
{

struct TeletextLine
{
    struct Part
    {
        uint8_t color = 0; // red, green and blue, from the lowest bit on
        std::wstring text;

        bool operator==(const Part&) const = default;
    };

    int row = 0;    // from 1 on
    int column = 0; // of the first letter
    int end = 0;    // after the last one
    std::vector<Part> parts;

    bool operator==(const TeletextLine&) const = default;
};

class TeletextPage
{
public:
    static constexpr int kRows = 25; // the first is only for the number of the page and the time
    static constexpr int kColumns = 40;

    // A row is sent as two bytes with its address and 40 more, in which the first bit of a character is the lowest.
    using Packet = std::array<uint8_t, 2 + kColumns>;
    static std::vector<Packet> Split(std::span<const uint8_t> data);

    // The number of the page that begins with a packet, if it says that it has subtitles.
    static std::optional<int> SubtitlesIn(const Packet& packet) noexcept;

    // The number is the one on the screen, but every digit has four bits.
    TeletextPage(int number, int firstAlphabet) noexcept;

    // Whether the page is sent once more from here on, perhaps with something else on it.
    bool BeginsWith(const Packet& packet) const noexcept;

    // Whether the packet belongs to the page.
    bool Read(const Packet& packet);

    // Something is missing in the broadcast. What comes next may belong to another page.
    void Interrupt() noexcept { m_isReceiving = false; }
    void Clear() noexcept;

    // The text that is seen in front of the film.
    std::vector<TeletextLine> Lines() const;

private:
    struct Row
    {
        std::array<uint8_t, kColumns> codes{};
        int transmission = 0;
    };

    // A letter that is not in the alphabet of the page
    struct Addition
    {
        int row = 0;
        int column = 0;
        int accent = 0; // none of them for one of the special characters
        uint8_t code = 0;
        int transmission = 0;
    };

    struct Header;
    static std::optional<Header> ReadHeader(const Packet& packet) noexcept;
    void ReadHeaderOfPage(const Header& header);
    void ReadAdditions(const Packet& packet);
    void ReadPresentation(const Packet& packet, std::optional<int>& firstAlphabet) const noexcept;
    int Alphabet() const noexcept;
    std::optional<TeletextLine> ReadLine(int row) const;
    std::wstring CharacterAt(int row, int column, bool isMosaic) const;

    const int m_number;
    const int m_guessedAlphabet;
    std::optional<int> m_alphabetOfMagazine; // the hundred pages this one belongs to
    std::optional<int> m_alphabetOfPage;
    int m_option = 0; // which of the eight alphabets it uses
    bool m_isHidden = false;
    bool m_isReceiving = false; // the next rows belong to this page
    int m_transmission = 0;     // how often it has been sent
    int m_rowOfAdditions = 0;
    std::array<Row, kRows> m_rows{};
    std::vector<Addition> m_additions;
};

} // namespace lc
