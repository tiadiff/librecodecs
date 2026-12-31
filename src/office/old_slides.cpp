#include "pch.h"

#include "office/old_slides.h"
#include "image/storage_file.h"
#include "office/bytes.h"
#include "office/format.h"
#include "office/old_drawing.h"

#include <cmath>
#include <map>

namespace lc
{
namespace
{

constexpr const wchar_t* kDocumentStream = L"PowerPoint Document";

enum Kind : uint16_t
{
    kDocument = 0x03e8,
    kAboutDocument = 0x03e9,
    kSlide = 0x03ee,
    kAboutSlide = 0x03ef,
    kEnvironment = 0x03f2,
    kSlideEntry = 0x03f3,
    kDrawingGroup = 0x040b,
    kDrawing = 0x040c,
    kDocumentLists = 0x07d0,
    kFonts = 0x07d5,
    kColors = 0x07f0,
    kPlaceholder = 0x0bc3,
    kTextNumber = 0x0f9e,
    kTextBegin = 0x0f9f,
    kWideText = 0x0fa0,
    kTextStyle = 0x0fa1,
    kMasterStyle = 0x0fa3,
    kRuler = 0x0fa6,
    kNarrowText = 0x0fa8,
    kFont = 0x0fb7,
    kLine = 0x0fba,
    kSlideNumber = 0x0fd8,
    kBeside = 0x0fd9,
    kAboutBeside = 0x0fda,
    kNumberLooks = 0x0fac,
    kAllNumberLooks = 0x0fae,
    kAboutNumberLooks = 0x0faf,
    kSlideList = 0x0ff0,
    kChange = 0x0ff5,
    kDate = 0x0ff7,
    kOtherDate = 0x0ff8,
    kHeader = 0x0ff9,
    kFooter = 0x0ffa,
    kAdditions = 0x1388,
    kAddition = 0x138b,
    kPlaces = 0x1772,

    // Those of drawings
    kAllDrawings = 0xf000,
    kSlideDrawing = 0xf002,
    kGroup = 0xf003,
    kShape = 0xf004,
    kUsualLook = 0xf00b,
    kTextBox = 0xf00d,
    kAnchor = 0xf010,
    kAboutShape = 0xf011,
};

// What a text is for
enum TextKind : uint32_t
{
    kTitleText = 0,
    kBodyText = 1,
    kOtherText = 4,
    kMiddleBodyText = 5,
    kMiddleTitleText = 6,
    kHalfBodyText = 7,
    kQuarterBodyText = 8,
    kTextKinds = 9,
};

// A place on a slide that waits for something
enum Holder : uint8_t
{
    kNoHolder = 0,
    kLastOfMaster = 6, // They only say how the same place looks on the slides.
    kDateHolder = 7,
    kNumberHolder = 8,
    kFooterHolder = 9,
    kHeaderHolder = 10,
};

constexpr size_t kLevels = 5;
constexpr uint32_t kFromScheme = 0xfe; // Below this one, a colour is one of those of the slide.
constexpr float kUnits = 8;            // of a point

// How a paragraph and its letters look. Lengths are written in 576ths of an inch, and shares in hundredths.
struct Look
{
    uint16_t bulletSwitches = 0; // whether there is one, and whether it has a font, a colour and a size of its own
    wchar_t bullet = L'\x2022';
    uint16_t bulletFont = 0;
    int bulletSize = 100;
    uint32_t bulletColor = 0;
    int side = 0;
    int lineHeight = 100;
    int before = 0;
    int after = 0;
    int left = 0;
    int first = 0;
    int usualTab = 576;
    std::vector<Tab> tabs;

    uint16_t style = 0;
    uint16_t font = 0;
    uint16_t easternFont = 0xffff;
    uint16_t symbolFont = 0xffff;
    int size = 18;
    int level = 0;
    uint32_t color = 0x01000000;
    int raised = 0;
};
using Levels = std::array<Look, kLevels>;

// Reads one number after the other. Behind the end, there are only zeros.
class NumberReader
{
public:
    explicit NumberReader(Bytes data) : m_rest(data) {}

    template <typename Number>
    Number Take()
    {
        const auto number = AtOrZero<Number>(m_rest, 0);
        m_rest = m_rest.subspan(std::min(sizeof(number), m_rest.size()));
        return number;
    }
    bool IsAtEnd() const noexcept { return m_rest.empty(); }

private:
    Bytes m_rest;
};

std::vector<Tab> ReadTabs(NumberReader& reader)
{
    std::vector<Tab> tabs;
    const auto count = reader.Take<uint16_t>();
    for (uint16_t i = 0; i < count && !reader.IsAtEnd(); ++i)
    {
        const auto place = reader.Take<int16_t>();
        const auto kind = reader.Take<uint16_t>();
        tabs.push_back({.place = static_cast<float>(place) / kUnits,
                        .side = kind == 1   ? Side::Middle
                                : kind == 2 ? Side::Right
                                            : Side::Left});
    }
    std::ranges::sort(tabs, {}, &Tab::place);
    return tabs;
}

// Only what is different from what was said before
void ReadParagraph(NumberReader& reader, Look& look)
{
    const auto mask = reader.Take<uint32_t>();
    const auto has = [&](int bit) { return (mask >> bit & 1) != 0; };
    constexpr uint32_t kBulletSwitches = 15;
    if ((mask & kBulletSwitches) != 0)
    {
        const auto given = reader.Take<uint16_t>();
        look.bulletSwitches = static_cast<uint16_t>((look.bulletSwitches & ~mask) | (given & mask & kBulletSwitches));
    }
    look.bullet = has(7) ? static_cast<wchar_t>(reader.Take<uint16_t>()) : look.bullet;
    look.bulletFont = has(4) ? reader.Take<uint16_t>() : look.bulletFont;
    look.bulletSize = has(6) ? reader.Take<int16_t>() : look.bulletSize;
    look.bulletColor = has(5) ? reader.Take<uint32_t>() : look.bulletColor;
    look.side = has(11) ? reader.Take<uint16_t>() : look.side;
    look.lineHeight = has(12) ? reader.Take<int16_t>() : look.lineHeight;
    look.before = has(13) ? reader.Take<int16_t>() : look.before;
    look.after = has(14) ? reader.Take<int16_t>() : look.after;
    look.left = has(8) ? reader.Take<int16_t>() : look.left;
    look.first = has(10) ? reader.Take<int16_t>() : look.first;
    look.usualTab = has(15) ? reader.Take<int16_t>() : look.usualTab;
    look.tabs = has(20) ? ReadTabs(reader) : look.tabs;
    if (has(16))
    {
        reader.Take<uint16_t>(); // where letters of different sizes stand on the line
    }
    if ((mask >> 17 & 7) != 0)
    {
        reader.Take<uint16_t>(); // where lines can end
    }
    if (has(21))
    {
        reader.Take<uint16_t>(); // from right to left
    }
}

void ReadLetters(NumberReader& reader, Look& look)
{
    const auto mask = reader.Take<uint32_t>();
    const auto has = [&](int bit) { return (mask >> bit & 1) != 0; };
    constexpr uint32_t kSwitches = 0x3eb7;
    if ((mask & kSwitches) != 0)
    {
        const auto given = reader.Take<uint16_t>();
        look.style = static_cast<uint16_t>((look.style & ~mask) | (given & mask & kSwitches));
    }
    look.font = has(16) ? reader.Take<uint16_t>() : look.font;
    look.easternFont = has(21) ? reader.Take<uint16_t>() : look.easternFont;
    if (has(22))
    {
        reader.Take<uint16_t>(); // the font for numbers and other signs
    }
    look.symbolFont = has(23) ? reader.Take<uint16_t>() : look.symbolFont;
    look.size = has(17) ? std::clamp<int>(reader.Take<uint16_t>(), 1, 4000) : look.size;
    look.color = has(18) ? reader.Take<uint32_t>() : look.color;
    look.raised = has(19) ? reader.Take<int16_t>() : look.raised;
}

// How the paragraphs of a list are numbered. PowerPoint 2000 has added that.
struct NumberLook
{
    bool isNumbered = false;
    int kind = 0;
    int first = 1;
};

std::vector<NumberLook> ReadNumberLooks(Bytes data)
{
    std::vector<NumberLook> looks;
    NumberReader reader(data);
    while (!reader.IsAtEnd())
    {
        NumberLook look;
        const auto paragraph = reader.Take<uint32_t>();
        if ((paragraph >> 23 & 1) != 0)
        {
            reader.Take<uint16_t>(); // a picture instead of a letter
        }
        look.isNumbered = (paragraph >> 25 & 1) != 0 && reader.Take<uint16_t>() != 0;
        if ((paragraph >> 24 & 1) != 0)
        {
            look.kind = reader.Take<uint16_t>();
            look.first = reader.Take<uint16_t>();
        }
        const auto letters = reader.Take<uint32_t>();
        if ((letters >> 20 & 1) != 0)
        {
            reader.Take<uint32_t>();
        }
        // Languages, and what somebody has checked
        const auto special = reader.Take<uint32_t>();
        for (const int bit : {0, 1, 2, 6})
        {
            if ((special >> bit & 1) != 0)
            {
                reader.Take<uint16_t>();
            }
        }
        if ((special >> 5 & 1) != 0)
        {
            reader.Take<uint32_t>();
        }
        looks.push_back(look);
    }
    return looks;
}

std::wstring WriteNumber(int number, int kind)
{
    struct Way
    {
        Numbering numbering;
        const wchar_t* before;
        const wchar_t* after;
    };
    constexpr Way kWays[] = {
        {Numbering::LowerLetter, L"", L"."}, {Numbering::UpperLetter, L"", L"."},  {Numbering::Decimal, L"", L")"},
        {Numbering::Decimal, L"", L"."},     {Numbering::LowerRoman, L"(", L")"},  {Numbering::LowerRoman, L"", L")"},
        {Numbering::LowerRoman, L"", L"."},  {Numbering::UpperRoman, L"", L"."},   {Numbering::LowerLetter, L"(", L")"},
        {Numbering::LowerLetter, L"", L")"}, {Numbering::UpperLetter, L"(", L")"}, {Numbering::UpperLetter, L"", L")"},
        {Numbering::Decimal, L"(", L")"},    {Numbering::Decimal, L"", L""},       {Numbering::UpperRoman, L"(", L")"},
        {Numbering::UpperRoman, L"", L")"},
    };
    const Way way = kind < std::ssize(kWays) ? kWays[kind] : kWays[3];
    return way.before + WriteListNumber(number, way.numbering) + way.after;
}

// A text as it is written in the file
struct Text
{
    struct Sign // a letter that stands for something else, such as the number of the slide
    {
        size_t place = 0;
        uint16_t kind = 0;
    };
    uint32_t kind = kOtherText;
    std::wstring letters;
    Bytes style;
    Bytes ruler;
    std::vector<Sign> signs;
    std::vector<NumberLook> numbers;
};

std::wstring ReadWide(Bytes data)
{
    std::wstring text(data.size() / 2, L'\0');
    memcpy(text.data(), data.data(), 2 * text.size());
    return text;
}

std::vector<Text> ReadTexts(std::span<const OldRecord> records)
{
    constexpr size_t kLongest = 20'000;
    std::vector<Text> texts;
    for (const OldRecord& record : records)
    {
        const Bytes data = record.data;
        if (record.kind == kTextBegin)
        {
            texts.push_back({.kind = AtOrZero<uint32_t>(data, 0)});
        }
        if (texts.empty())
        {
            continue;
        }
        Text& text = texts.back();
        switch (record.kind)
        {
        case kWideText:
            text.letters = ReadWide(data.first(std::min(data.size(), 2 * kLongest)));
            break;
        case kNarrowText:
            text.letters.assign(data.begin(), data.begin() + static_cast<ptrdiff_t>(std::min(data.size(), kLongest)));
            break;
        case kTextStyle:
            text.style = data;
            break;
        case kRuler:
            text.ruler = data;
            break;
        case kSlideNumber:
        case kDate:
        case kOtherDate:
        case kHeader:
        case kFooter:
            text.signs.push_back({AtOrZero<uint32_t>(data, 0), record.kind});
            break;
        default:
            break;
        }
    }
    return texts;
}

class OldSlideReader
{
public:
    explicit OldSlideReader(const StorageFile& storage)
        : m_file(storage.Read(kDocumentStream)), m_pictures(storage.Read(L"Pictures"))
    {
        FindPlaces(storage.Read(L"Current User"));
    }

    std::unique_ptr<PrintedPage> Read()
    {
        const std::vector<OldRecord> document = ReadOldRecords(ObjectOf(m_documentNumber, kDocument).data);
        const auto find = [&](uint16_t kind) {
            const auto found = std::ranges::find(document, kind, &OldRecord::kind);
            return found != document.end() ? found->data : Bytes();
        };
        const Bytes about = find(kAboutDocument);
        const Frame paper = {0, 0, static_cast<float>(At<int32_t>(about, 0)) / kUnits,
                             static_cast<float>(At<int32_t>(about, 4)) / kUnits};
        m_firstNumber = AtOrZero<uint16_t>(about, 32);
        ReadEnvironment(find(kEnvironment));
        for (const OldRecord& record : document)
        {
            constexpr int kSlides = 0;
            constexpr int kMasters = 1;
            if (record.kind == kSlideList && record.instance == kSlides)
            {
                ReadFirstSlide(record.data);
            }
            else if (record.kind == kSlideList && record.instance == kMasters)
            {
                for (const OldRecord& entry : ReadOldRecords(record.data))
                {
                    if (entry.kind == kSlideEntry)
                    {
                        m_masters[AtOrZero<uint32_t>(entry.data, 12)] = AtOrZero<uint32_t>(entry.data, 0);
                    }
                }
            }
        }
        FindSheets();
        ReadStyles();
        ReadNumbers(find(kDocumentLists));

        auto page = std::make_unique<PrintedPage>(paper.Width(), paper.Height());
        const auto complete = [this](OldShape& shape, Bytes records) { Complete(shape, records, 0); };
        const auto write = [this](PrintedPage& target, const OldShape& shape, Bytes records, const Frame& frame) {
            WriteText(target, shape, records, frame);
        };
        m_drawings =
            OldDrawings({.colorOf = [this](uint32_t number) { return ColorOf(number); }, .typesetter = &m_typesetter},
                        write, complete);
        const Bytes all = FindOldRecord(find(kDrawingGroup), kAllDrawings).data;
        m_usual = ReadOldShape(all);
        m_drawings.UseFile(m_pictures);
        m_drawings.Add(all);
        for (const Sheet& sheet : m_sheets)
        {
            m_drawings.Add(sheet.drawing);
        }
        ReadBeside(find);
        DrawPaper(*page, paper);
        for (size_t i = m_sheets.size(); i > 0; --i)
        {
            m_isMaster = i > 1;
            if (i <= m_visibleSheets)
            {
                DrawSheet(*page, m_sheets[i - 1]);
            }
        }
        return page;
    }

private:
    // The slide, or one of the masters behind it
    struct Sheet
    {
        std::vector<OldRecord> records;
        Bytes drawing;
        uint16_t switches = 0; // what it takes from the one behind it

        Bytes Find(uint16_t kind) const
        {
            const auto found = std::ranges::find(records, kind, &OldRecord::kind);
            return found != records.end() ? found->data : Bytes();
        }
    };
    static constexpr uint16_t kSameObjects = 1;
    static constexpr uint16_t kSameColors = 2;
    static constexpr uint16_t kSamePaper = 4;

    // --- The file ---------------------------------------------------------------------------------------------------

    OldRecord RecordAt(size_t place) const
    {
        constexpr size_t kHeader = 8;
        Require(place <= m_file.size() && kHeader <= m_file.size() - place);
        const Bytes data = Bytes(m_file).subspan(place);
        const size_t length = AtOrZero<uint32_t>(data, 4);
        const std::vector<OldRecord> records =
            ReadOldRecords(data.first(kHeader + std::min(length, data.size() - kHeader)));
        Require(!records.empty());
        return records[0];
    }

    OldRecord ObjectOf(uint32_t number, uint16_t kind) const
    {
        const auto place = m_places.find(number);
        Require(place != m_places.end());
        const OldRecord record = RecordAt(place->second);
        Require(kind == 0 || record.kind == kind);
        return record;
    }

    // Whoever changes something writes it at the end of the file. The last change tells where everything is that it has
    // changed, and where the change before that is.
    void FindPlaces(const std::vector<uint8_t>& user)
    {
        constexpr uint32_t kHasPassword = 0xf3d1c4df;
        THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, AtOrZero<uint32_t>(user, 12) == kHasPassword);
        size_t place = AtOrZero<uint32_t>(user, 16);
        const auto isChange = [&](size_t at) { return AtOrZero<uint16_t>(m_file, at + 2) == kChange; };
        if (!isChange(place))
        {
            // Then it has to be found.
            constexpr size_t kHeader = 8;
            size_t next = 0;
            while (next + kHeader <= m_file.size())
            {
                place = isChange(next) ? next : place;
                next += kHeader + AtOrZero<uint32_t>(m_file, next + 4);
            }
        }
        constexpr int kMostChanges = 2000;
        for (int i = 0; i < kMostChanges && isChange(place); ++i)
        {
            const Bytes change = RecordAt(place).data;
            if (i == 0)
            {
                m_documentNumber = At<uint32_t>(change, 16);
                constexpr size_t kPassword = 28;
                THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, AtOrZero<uint32_t>(change, kPassword) != 0);
            }
            NumberReader places(RecordAt(At<uint32_t>(change, 12)).data);
            while (!places.IsAtEnd())
            {
                const auto entry = places.Take<uint32_t>();
                const uint32_t first = entry & 0xfffff;
                for (uint32_t which = 0; which < entry >> 20 && !places.IsAtEnd(); ++which)
                {
                    m_places.try_emplace(first + which, places.Take<uint32_t>());
                }
            }
            const size_t before = At<uint32_t>(change, 8);
            if (before == 0 || before >= place)
            {
                break;
            }
            place = before;
        }
    }

    void ReadEnvironment(Bytes environment)
    {
        for (const OldRecord& record : ReadOldRecords(environment))
        {
            if (record.kind == kFonts)
            {
                for (const OldRecord& font : ReadOldRecords(record.data))
                {
                    if (font.kind == kFont)
                    {
                        const std::wstring name = ReadWide(font.data.first(std::min<size_t>(font.data.size(), 64)));
                        m_fonts[font.instance] = name.c_str(); // It ends with the first zero.
                    }
                }
            }
            else if (record.kind == kMasterStyle && record.instance == kOtherText)
            {
                ReadLevels(record.data, false, m_styles[kOtherText]);
            }
        }
    }

    // What newer versions have added to something is behind the name of the version.
    static Bytes FindAddition(Bytes records, uint16_t kind)
    {
        for (const OldRecord& addition : ReadOldRecords(FindOldRecord(records, kAdditions).data))
        {
            const std::wstring name = ReadWide(FindOldRecord(addition.data, kLine).data);
            if (name == L"___PPT9")
            {
                return FindOldRecord(FindOldRecord(addition.data, kAddition).data, kind).data;
            }
        }
        return {};
    }

    // The first entry in the list, with the texts of the places that wait for one
    void ReadFirstSlide(Bytes list)
    {
        const std::vector<OldRecord> records = ReadOldRecords(list);
        const auto first = std::ranges::find(records, kSlideEntry, &OldRecord::kind);
        if (first == records.end() || !m_texts.empty() || m_slideNumber != 0)
        {
            return;
        }
        m_slideNumber = At<uint32_t>(first->data, 0);
        m_slideName = AtOrZero<uint32_t>(first->data, 12);
        const auto next = std::ranges::find(first + 1, records.end(), kSlideEntry, &OldRecord::kind);
        m_texts = ReadTexts(std::span(first + 1, next));
    }

    // The slide, and all masters behind it
    void FindSheets()
    {
        constexpr size_t kMostSheets = 4;
        uint32_t number = m_slideNumber;
        while (m_sheets.size() < kMostSheets && m_places.contains(number))
        {
            Sheet sheet{.records = ReadOldRecords(ObjectOf(number, 0).data)};
            sheet.drawing = FindOldRecord(sheet.Find(kDrawing), kSlideDrawing).data;
            const Bytes about = sheet.Find(kAboutSlide);
            sheet.switches = AtOrZero<uint16_t>(about, 20);
            const auto master = m_masters.find(AtOrZero<uint32_t>(about, 12));
            m_sheets.push_back(std::move(sheet));
            if (master == m_masters.end() || master->second == number)
            {
                break;
            }
            number = master->second;
        }
        Require(!m_sheets.empty());
        while (m_visibleSheets < m_sheets.size() && (m_sheets[m_visibleSheets - 1].switches & kSameObjects) != 0)
        {
            ++m_visibleSheets;
        }
        // The colours are those of the first one that has its own.
        size_t colors = 0;
        while (colors + 1 < m_sheets.size() && (m_sheets[colors].switches & kSameColors) != 0)
        {
            ++colors;
        }
        for (const OldRecord& record : m_sheets[colors].records)
        {
            if (record.kind == kColors && record.instance == 1)
            {
                for (size_t i = 0; i < m_colors.size(); ++i)
                {
                    m_colors[i] = FromBytes(AtOrZero<uint32_t>(record.data, 4 * i));
                }
            }
        }
    }

    static uint32_t FromBytes(uint32_t color) noexcept
    {
        return 0xff000000 | (color & 255) << 16 | (color & 0xff00) | (color >> 16 & 255);
    }

    uint32_t ColorOf(uint32_t number) const noexcept { return number < m_colors.size() ? m_colors[number] : 0; }

    // The colour of letters is one of the scheme, or is written there itself.
    uint32_t ColorOfText(uint32_t color) const noexcept
    {
        const uint32_t which = color >> 24;
        return which < m_colors.size() ? m_colors[which] : which == kFromScheme ? FromBytes(color) : ColorOf(1);
    }

    // --- Styles -----------------------------------------------------------------------------------------------------

    // Each level looks like the one above it, apart from what it says.
    static void ReadLevels(Bytes data, bool hasNumbers, Levels& levels)
    {
        NumberReader reader(data);
        const auto count = std::min<size_t>(reader.Take<uint16_t>(), kLevels);
        for (size_t i = 0; i < count && !reader.IsAtEnd(); ++i)
        {
            if (hasNumbers)
            {
                reader.Take<uint16_t>();
            }
            Look look = levels[i];
            ReadParagraph(reader, look);
            ReadLetters(reader, look);
            // Those below look the same until they say something else.
            std::fill(levels.begin() + static_cast<ptrdiff_t>(i), levels.end(), look);
        }
    }

    void ReadStyles()
    {
        // Some kinds of text only say in which way they are different from another one.
        const std::vector<OldRecord>& master = m_sheets.back().records;
        const auto read = [&](uint32_t kind) {
            for (const OldRecord& record : master)
            {
                if (record.kind == kMasterStyle && record.instance == static_cast<int>(kind))
                {
                    ReadLevels(record.data, kind >= kMiddleBodyText, m_styles[kind]);
                }
            }
        };
        read(kTitleText);
        read(kBodyText);
        m_styles[kMiddleTitleText] = m_styles[kTitleText];
        m_styles[kMiddleBodyText] = m_styles[kHalfBodyText] = m_styles[kQuarterBodyText] = m_styles[kBodyText];
        for (const uint32_t kind : {kMiddleBodyText, kMiddleTitleText, kHalfBodyText, kQuarterBodyText})
        {
            read(kind);
        }
    }

    // The same for the texts that are not in the slide itself: one after the other, each behind the name of its slide
    void ReadNumbers(Bytes lists)
    {
        std::optional<uint32_t> kind;
        for (const OldRecord& record : ReadOldRecords(FindAddition(lists, kAllNumberLooks)))
        {
            if (record.kind == kAboutNumberLooks)
            {
                const bool isHere = AtOrZero<uint32_t>(record.data, 0) == m_slideName;
                kind = isHere ? std::optional(AtOrZero<uint32_t>(record.data, 4)) : std::nullopt;
            }
            else if (record.kind == kNumberLooks && kind)
            {
                const auto text = std::ranges::find_if(
                    m_texts, [&](const Text& each) { return each.kind == *kind && each.numbers.empty(); });
                if (text != m_texts.end())
                {
                    text->numbers = ReadNumberLooks(record.data);
                }
            }
        }
    }

    // A ruler changes where the lines of each level begin.
    static void ReadRuler(Bytes data, Levels& levels)
    {
        NumberReader reader(data);
        const auto mask = reader.Take<uint32_t>();
        if ((mask & 2) != 0)
        {
            reader.Take<int16_t>(); // how many levels there are
        }
        const std::optional<int> usualTab = (mask & 1) != 0 ? std::optional<int>(reader.Take<int16_t>()) : std::nullopt;
        const std::optional<std::vector<Tab>> tabs = (mask & 4) != 0 ? std::optional(ReadTabs(reader)) : std::nullopt;
        for (size_t i = 0; i < kLevels; ++i)
        {
            Look& look = levels[i];
            look.usualTab = usualTab.value_or(look.usualTab);
            look.tabs = tabs.value_or(look.tabs);
            look.left = (mask >> (3 + i) & 1) != 0 ? reader.Take<int16_t>() : look.left;
            look.first = (mask >> (8 + i) & 1) != 0 ? reader.Take<int16_t>() : look.first;
        }
    }

    // --- Texts ------------------------------------------------------------------------------------------------------

    std::wstring FontOf(uint16_t number) const
    {
        const auto font = m_fonts.find(number);
        return font != m_fonts.end() && !font->second.empty() ? font->second : L"Arial";
    }

    // One number is enough for the kind of a space: below 0, it is a length, and otherwise a share.
    static float SpaceOf(int space, float size) noexcept
    {
        constexpr float kLine = 1.2f;
        return space < 0 ? static_cast<float>(-space) / kUnits : static_cast<float>(space) / 100 * size * kLine;
    }

    std::vector<Block> MakeBlocks(Text text, bool isWrapped) const
    {
        ReplaceSigns(text);
        Levels levels = m_styles[text.kind < kTextKinds ? text.kind : kOtherText];
        ReadRuler(text.ruler, levels);

        // First how the paragraphs look, then the letters, both with the number of letters for which that counts
        const size_t length = text.letters.size();
        NumberReader reader(text.style);
        std::vector<Look> looks(length + 1, levels[0]);
        for (size_t place = 0; place <= length && !reader.IsAtEnd();)
        {
            const size_t count = std::max<size_t>(reader.Take<uint32_t>(), 1);
            const auto level = std::min<size_t>(reader.Take<uint16_t>(), kLevels - 1);
            Look look = levels[level];
            look.level = static_cast<int>(level);
            ReadParagraph(reader, look);
            const size_t end = std::min(count, looks.size() - place) + place;
            std::fill(looks.begin() + static_cast<ptrdiff_t>(place), looks.begin() + static_cast<ptrdiff_t>(end), look);
            place = end;
        }
        std::vector<size_t> changes; // where the letters change
        for (size_t place = 0; place <= length && !reader.IsAtEnd();)
        {
            const size_t count = std::max<size_t>(reader.Take<uint32_t>(), 1);
            const size_t end = std::min(count, looks.size() - place) + place;
            NumberReader same = reader;
            for (size_t i = place; i < end; ++i)
            {
                // It counts for paragraphs of several levels, which look different before that.
                const bool isNew = i == place || text.letters[i - 1] == L'\r';
                if (isNew)
                {
                    same = reader;
                    ReadLetters(same, looks[i]);
                }
                else
                {
                    CopyLetters(looks[i - 1], looks[i]);
                }
            }
            reader = same;
            changes.push_back(place);
            place = end;
        }

        std::vector<Block> blocks;
        std::array<int, kLevels> numbers{};
        for (size_t begin = 0; begin <= length;)
        {
            const size_t end = std::min(text.letters.find(L'\r', begin), length);
            Block block{.paragraph = MakeParagraph(looks[begin])};
            Paragraph& paragraph = *block.paragraph;
            paragraph.isWrapped = isWrapped;
            for (size_t place = begin; place < end;)
            {
                const auto change = std::ranges::upper_bound(changes, place);
                const size_t next = change != changes.end() ? std::min(*change, end) : end;
                std::wstring part = text.letters.substr(place, next - place);
                std::ranges::replace(part, L'\v', L'\n');
                Letters letters = LettersOf(looks[place]);
                const bool isSymbol = part[0] >= 0xf000 && part[0] < 0xf100 && looks[place].symbolFont != 0xffff;
                letters.font = isSymbol ? FontOf(looks[place].symbolFont) : letters.font;
                paragraph.pieces.push_back({.text = std::move(part), .letters = std::move(letters)});
                place = next;
            }
            paragraph.end = LettersOf(looks[end]);
            if (blocks.empty())
            {
                paragraph.before = 0;
            }
            AddBullet(looks[begin], text.numbers, numbers, paragraph);
            blocks.push_back(std::move(block));
            begin = end + 1;
        }
        return blocks;
    }

    static void CopyLetters(const Look& from, Look& to)
    {
        to.style = from.style;
        to.font = from.font;
        to.easternFont = from.easternFont;
        to.symbolFont = from.symbolFont;
        to.size = from.size;
        to.color = from.color;
        to.raised = from.raised;
    }

    Letters LettersOf(const Look& look) const
    {
        constexpr float kSmaller = 0.66f;
        return {.font = FontOf(look.font),
                .eastern = look.easternFont != 0xffff ? FontOf(look.easternFont) : std::wstring(),
                .size = static_cast<float>(look.size),
                .color = ColorOfText(look.color),
                .isBold = (look.style & 1) != 0,
                .isItalic = (look.style & 2) != 0,
                .isUnderlined = (look.style & 4) != 0,
                .raised = static_cast<float>(look.raised) / 100,
                .smaller = look.raised != 0 ? kSmaller : 1};
    }

    static Paragraph MakeParagraph(const Look& look)
    {
        const auto size = static_cast<float>(look.size);
        const float left = static_cast<float>(look.left) / kUnits;
        return {.side = look.side == 1   ? Side::Middle
                        : look.side == 2 ? Side::Right
                        : look.side == 3 ? Side::Both
                                         : Side::Left,
                .left = left,
                .first = static_cast<float>(look.first) / kUnits - left,
                .before = SpaceOf(look.before, size),
                .after = SpaceOf(look.after, size),
                .lineHeight = look.lineHeight < 0
                                  ? LineHeight{LineHeight::Kind::Exactly, static_cast<float>(-look.lineHeight) / kUnits}
                                  : LineHeight{LineHeight::Kind::Times,
                                               std::max(static_cast<float>(look.lineHeight), 1.0f) / 100},
                .tabs = look.tabs,
                .usualTab = std::max(static_cast<float>(look.usualTab), 1.0f) / kUnits};
    }

    void AddBullet(const Look& look, const std::vector<NumberLook>& ways, std::array<int, kLevels>& numbers,
                   Paragraph& paragraph) const
    {
        // The first letter tells which way of numbering the paragraph has.
        const size_t which = look.style >> 10 & 15;
        const NumberLook way = which < ways.size() ? ways[which] : NumberLook();
        const auto level = static_cast<size_t>(look.level);
        std::fill(numbers.begin() + static_cast<ptrdiff_t>(level) + 1, numbers.end(), 0);
        const bool isEmpty =
            std::ranges::all_of(paragraph.pieces, [](const Piece& piece) { return piece.text.empty(); });
        const auto isOn = [&](int bit) { return (look.bulletSwitches >> bit & 1) != 0; };
        if (!isOn(0) || isEmpty || look.bullet == 0)
        {
            numbers[level] = isEmpty ? numbers[level] : 0;
            return;
        }
        numbers[level] = way.isNumbered ? numbers[level] + 1 : 0;
        const std::wstring sign =
            way.isNumbered ? WriteNumber(way.first + numbers[level] - 1, way.kind) : std::wstring(1, look.bullet);
        Letters letters = paragraph.pieces[0].letters;
        letters.isUnderlined = false;
        letters.raised = 0;
        letters.smaller = 1;
        letters.font = isOn(1) && !way.isNumbered ? FontOf(look.bulletFont) : letters.font;
        letters.color = isOn(2) ? ColorOfText(look.bulletColor) : letters.color;
        const auto size = static_cast<float>(look.bulletSize);
        letters.size = !isOn(3)   ? letters.size
                       : size < 0 ? -size
                                  : letters.size * std::clamp(size, 25.0f, 400.0f) / 100;
        paragraph.pieces.insert(paragraph.pieces.begin(),
                                {.text = sign + (paragraph.first < 0 ? L"\t" : L""), .letters = letters});
    }

    // Numbers, dates and so on. The letters behind them stay where they are, so that they still look the same.
    void ReplaceSigns(Text& text) const
    {
        for (const Text::Sign& sign : text.signs)
        {
            if (sign.place >= text.letters.size())
            {
                continue;
            }
            const std::wstring& other = sign.kind == kFooter      ? m_footer
                                        : sign.kind == kHeader    ? m_header
                                        : sign.kind == kOtherDate ? m_date
                                                                  : kNothing;
            const std::wstring instead = sign.kind == kSlideNumber ? std::to_wstring(m_firstNumber) : other;
            if (text.letters.size() == 1)
            {
                text.letters = instead; // In most cases, there is nothing else.
                return;
            }
            text.letters[sign.place] = instead.empty() ? L' ' : instead[0];
        }
    }

    void WriteText(PrintedPage& page, const OldShape& shape, Bytes records, const Frame& frame)
    {
        const std::vector<OldRecord> box = ReadOldRecords(FindOldRecord(records, kTextBox).data);
        std::vector<Text> texts = ReadTexts(box);
        if (!texts.empty())
        {
            texts[0].numbers = ReadNumberLooks(FindAddition(FindOldRecord(records, kAboutShape).data, kNumberLooks));
        }
        const auto reference = std::ranges::find(box, kTextNumber, &OldRecord::kind);
        if (reference != box.end() && !m_isMaster)
        {
            const auto number = AtOrZero<uint32_t>(reference->data, 0);
            texts = number < m_texts.size() ? std::vector<Text>{m_texts[number]} : std::vector<Text>();
        }
        if (texts.empty() || texts[0].letters.empty())
        {
            return;
        }
        constexpr uint32_t kIsNotWrapped = 2;
        const bool isWrapped = shape.Get(OldShape::kTextWrap) != kIsNotWrapped;
        const auto outside = page.Turned();
        auto [inside, side] = FindOldText(shape, TurnLikeOldShape(page, shape, frame, true));
        // Letters can also go up or down.
        const uint32_t direction = shape.Get(OldShape::kTextDirection);
        if (direction == 1 || direction == 2 || direction == 3)
        {
            const D2D1_POINT_2F middle = {(inside.left + inside.right) / 2, (inside.top + inside.bottom) / 2};
            const float width = inside.Height() / 2;
            const float height = inside.Width() / 2;
            const auto turned = page.Turned();
            inside = {middle.x - width, middle.y - height, middle.x + width, middle.y + height};
            page.Turn(D2D1::Matrix3x2F::Rotation(direction == 2 ? -90.0f : 90.0f, middle) *
                      *D2D1::Matrix3x2F::ReinterpretBaseType(&turned));
        }
        LaidText(m_typesetter, MakeBlocks(std::move(texts[0]), isWrapped), inside.Width()).Draw(page, inside, side);
        page.Turn(outside);
    }

    // --- Shapes -----------------------------------------------------------------------------------------------------

    static uint8_t HolderOf(Bytes shape)
    {
        return AtOrZero<uint8_t>(FindOldRecord(FindOldRecord(shape, kAboutShape).data, kPlaceholder).data, 4);
    }

    // What a shape does not say itself is written in the same place of the master, or is the same for all of them.
    void Complete(OldShape& shape, Bytes records, int depth) const
    {
        constexpr int kMostMasters = 3;
        const uint32_t master = shape.Get(OldShape::kMaster);
        if (master != 0 && depth < kMostMasters)
        {
            OldShape other = m_drawings.Read(master);
            Complete(other, {}, depth + 1);
            shape.TakeFrom(other);
        }
        if (depth > 0)
        {
            return;
        }
        if (HolderOf(records) != kNoHolder || shape.Get(OldShape::kPicture) != 0)
        {
            // Pictures and places for something have no colour of their own.
            constexpr uint32_t kIsFilled = 0x10;
            constexpr uint32_t kIsDrawn = 8;
            shape.TakeFrom(
                {.values = {{OldShape::kFillSwitches, kIsFilled << 16}, {OldShape::kLineSwitches, kIsDrawn << 16}}});
        }
        shape.TakeFrom(m_usual);
    }

    void DrawPaper(PrintedPage& page, const Frame& paper)
    {
        size_t which = 0;
        while (which + 1 < m_sheets.size() && (m_sheets[which].switches & kSamePaper) != 0)
        {
            ++which;
        }
        OldShape shape = ReadOldShape(FindOldRecord(m_sheets[which].drawing, kShape).data);
        const OldArtist artist = m_drawings.Artist();
        shape.values.try_emplace(OldShape::kFillColor, 0x08000000); // the first one of the scheme
        const Paint paint = ReadOldPaint(shape, artist);
        page.Fill(paper, ColorOf(0));
        page.Fill(Outline::Around(paper), paint, paper);
    }

    // What is above and below everything on a slide
    template <typename Find>
    void ReadBeside(const Find& find)
    {
        const Bytes own = m_sheets[0].Find(kBeside);
        const std::vector<OldRecord> records = ReadOldRecords(own.empty() ? find(kBeside) : own);
        for (const OldRecord& record : records)
        {
            if (record.kind == kAboutBeside)
            {
                m_beside = AtOrZero<uint16_t>(record.data, 2);
            }
            else if (record.kind == kLine)
            {
                (record.instance == 0 ? m_date : record.instance == 1 ? m_header : m_footer) = ReadWide(record.data);
            }
        }
    }

    // Whether a master draws this on the slide
    bool IsVisible(uint8_t holder) const noexcept
    {
        constexpr uint16_t kHasDate = 1;
        constexpr uint16_t kHasNumber = 8;
        constexpr uint16_t kHasHeader = 16;
        constexpr uint16_t kHasFooter = 32;
        const uint16_t wanted = holder == kDateHolder     ? kHasDate
                                : holder == kNumberHolder ? kHasNumber
                                : holder == kHeaderHolder ? kHasHeader
                                : holder == kFooterHolder ? kHasFooter
                                                          : uint16_t{0};
        return !m_isMaster || holder == kNoHolder ||
               (holder > kLastOfMaster && (wanted == 0 || (m_beside & wanted) != 0));
    }

    void DrawSheet(PrintedPage& page, const Sheet& sheet)
    {
        // The first shape in the group stands for the slide.
        const auto frameOf = [](Bytes shape) -> std::optional<Frame> {
            const Bytes data = FindOldRecord(shape, kAnchor).data;
            const bool isShort = data.size() < 16;
            const auto number = [&](size_t which) {
                return static_cast<float>(isShort ? int{AtOrZero<int16_t>(data, 2 * which)}
                                                  : AtOrZero<int32_t>(data, 4 * which)) /
                       kUnits;
            };
            return data.size() >= 8 ? std::optional(Frame{number(1), number(0), number(2), number(3)}) : std::nullopt;
        };
        for (const OldRecord& record : ReadOldRecords(FindOldRecord(sheet.drawing, kGroup).data))
        {
            const bool isGroup = record.kind == kGroup;
            const Bytes shape = isGroup ? FindOldRecord(record.data, kShape).data : record.data;
            const std::optional<Frame> frame = isGroup || record.kind == kShape ? frameOf(shape) : std::nullopt;
            if (!frame || !IsVisible(isGroup ? uint8_t{kNoHolder} : HolderOf(shape)))
            {
                continue;
            }
            if (isGroup)
            {
                m_drawings.DrawGroup(page, record.data, *frame);
            }
            else
            {
                m_drawings.DrawShape(page, record.data, *frame);
            }
        }
    }

    inline static const std::wstring kNothing;

    const std::vector<uint8_t> m_file;
    const std::vector<uint8_t> m_pictures;
    std::map<uint32_t, uint32_t> m_places; // of everything that has a number
    uint32_t m_documentNumber = 0;
    uint32_t m_slideNumber = 0;
    uint32_t m_slideName = 0;
    int m_firstNumber = 1;
    std::map<uint32_t, uint32_t> m_masters; // They have other numbers in the slides.
    std::vector<Sheet> m_sheets;
    size_t m_visibleSheets = 1;
    std::vector<Text> m_texts;
    std::map<int, std::wstring> m_fonts;
    std::array<Levels, kTextKinds> m_styles;
    std::array<uint32_t, 8> m_colors = {0xffffffff, 0xff000000, 0xff808080, 0xff000000,
                                        0xffbbe0e3, 0xff333399, 0xff009999, 0xff99cc00};
    OldDrawings m_drawings;
    OldShape m_usual;
    Typesetter m_typesetter;
    uint16_t m_beside = 0; // what is above and below the slide
    std::wstring m_date;
    std::wstring m_header;
    std::wstring m_footer;
    bool m_isMaster = false; // It is drawn now.
};

} // namespace

bool IsOldPresentation(const StorageFile& storage) noexcept
{
    return storage.Has(kDocumentStream);
}

std::unique_ptr<PictureReader> OpenOldPresentation(const StorageFile& storage)
{
    return OldSlideReader(storage).Read();
}

} // namespace lc
