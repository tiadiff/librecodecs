#include "pch.h"

#include "image/dicom_file.h"

#include <charconv>
#include <cmath>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <shlwapi.h>
#include <wincodec.h>
#include <zlib.h>

namespace lc
{
namespace
{

constexpr uint32_t kUnknownLength = 0xffffffff;
constexpr int64_t kBeginning = 128; // for whatever a program wants, and then comes the name of the format

// The elements that matter. The first half of the number is a group.
enum Tag : uint32_t
{
    kSyntax = 0x00020010,
    kSensorSpacing = 0x00181164,
    kChannels = 0x00280002,
    kColors = 0x00280004,
    kPlanes = 0x00280006,
    kCount = 0x00280008,
    kHeight = 0x00280010,
    kWidth = 0x00280011,
    kSpacing = 0x00280030,
    kAspect = 0x00280034,
    kAllocated = 0x00280100,
    kStored = 0x00280101,
    kHighest = 0x00280102,
    kSign = 0x00280103,
    kPadding = 0x00280120,
    kMiddle = 0x00281050,
    kRange = 0x00281051,
    kIntercept = 0x00281052,
    kSlope = 0x00281053,
    kPaletteForm = 0x00281101, // and two more for green and blue
    kPalette = 0x00281201,     //
    kPaletteInPieces = 0x00281221,
    kMeaning = 0x00283000,
    kTableForm = 0x00283002,
    kTable = 0x00283006,
    kBrightness = 0x00283010,
    kProfile = 0x00282000,
    kMeasures = 0x00289110,
    kBrightnessOfPart = 0x00289132,
    kMeaningOfPart = 0x00289145,
    kForAll = 0x52009229,
    kForEach = 0x52009230,
    kRealPicture = 0x7fe00008,
    kLongRealPicture = 0x7fe00009,
    kPicture = 0x7fe00010,
    kItem = 0xfffee000,
    kEndOfItem = 0xfffee00d,
    kEndOfSequence = 0xfffee0dd,
};

constexpr uint32_t kSequences[] = {kMeaning,       kBrightness, kMeasures, kBrightnessOfPart,
                                   kMeaningOfPart, kForAll,     kForEach};

struct Syntax
{
    std::string_view name; // or its beginning
    DicomCoding coding;
};

// How a file is stored is said with one of these numbers. The first ones have other differences.
constexpr std::string_view kPlainSyntax = "1.2.840.10008.1.2";
constexpr std::string_view kDeflatedSyntax = "1.2.840.10008.1.2.1.99";
constexpr std::string_view kBigEndianSyntax = "1.2.840.10008.1.2.2";
constexpr std::string_view kBigEndianPictureSyntax = "1.2.840.113619.5.2"; // only the picture, by General Electric
constexpr std::array kCompressed = {
    Syntax{"1.2.840.10008.1.2.4.50", DicomCoding::Jpeg},
    Syntax{"1.2.840.10008.1.2.4.51", DicomCoding::Jpeg},
    Syntax{"1.2.840.10008.1.2.4.57", DicomCoding::LosslessJpeg},
    Syntax{"1.2.840.10008.1.2.4.70", DicomCoding::LosslessJpeg},
    Syntax{"1.2.840.10008.1.2.4.80", DicomCoding::JpegLs},
    Syntax{"1.2.840.10008.1.2.4.81", DicomCoding::JpegLs},
    Syntax{"1.2.840.10008.1.2.4.9", DicomCoding::Jpeg2000},
    Syntax{"1.2.840.10008.1.2.4.20", DicomCoding::Jpeg2000},
    Syntax{"1.2.840.10008.1.2.4.11", DicomCoding::JpegXl},
    Syntax{"1.2.840.10008.1.2.4.100", DicomCoding::Mpeg2},
    Syntax{"1.2.840.10008.1.2.4.101", DicomCoding::Mpeg2},
    Syntax{"1.2.840.10008.1.2.4.107", DicomCoding::Hevc},
    Syntax{"1.2.840.10008.1.2.4.108", DicomCoding::Hevc},
    Syntax{"1.2.840.10008.1.2.4.10", DicomCoding::H264},
    Syntax{"1.2.840.10008.1.2.5", DicomCoding::RunLengths},
    Syntax{"1.2.840.10008.1.2.8.1", DicomCoding::Deflated},
};

bool IsOneOf(uint32_t tag, std::span<const uint32_t> tags) noexcept
{
    return std::ranges::find(tags, tag) != tags.end();
}

// The kinds of values whose length has four bytes.
bool HasLongLength(std::array<char, 2> kind) noexcept
{
    constexpr std::string_view kKinds[] = {"OB", "OD", "OF", "OL", "OV", "OW", "SQ",
                                           "SV", "UC", "UN", "UR", "UT", "UV"};
    return std::ranges::find(kKinds, std::string_view(kind.data(), kind.size())) != std::end(kKinds);
}

bool IsKind(std::array<char, 2> kind, std::string_view name) noexcept
{
    return std::string_view(kind.data(), kind.size()) == name;
}

bool IsLetter(char character) noexcept
{
    return character >= 'A' && character <= 'Z';
}

// As much as there is.
std::vector<uint8_t> Inflate(std::span<const uint8_t> compressed)
{
    constexpr size_t kLongest = 512 * 1024 * 1024;
    z_stream stream{};
    THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&stream, -MAX_WBITS) != Z_OK);
    const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
    stream.next_in = const_cast<uint8_t*>(compressed.data());
    stream.avail_in = static_cast<uInt>(compressed.size());
    std::vector<uint8_t> content(256 * 1024);
    size_t length = 0;
    for (int result = Z_OK; result == Z_OK;)
    {
        if (length == content.size())
        {
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length >= kLongest);
            content.resize(2 * length);
        }
        stream.next_out = content.data() + length;
        stream.avail_out = static_cast<uInt>(content.size() - length);
        result = inflate(&stream, Z_NO_FLUSH);
        length = content.size() - stream.avail_out;
    }
    content.resize(length);
    return content;
}

// Puts the numbers of a table together from pieces: some as they are, some on a straight line from the last one, and
// some that were there before.
class TableBuilder
{
public:
    TableBuilder(std::span<const uint16_t> data, size_t count) : m_data(data), m_count(count) {}

    std::vector<uint16_t> Build()
    {
        while (m_entries.size() < m_count && Add(m_place, true))
        {
        }
        m_entries.resize(m_count);
        return std::move(m_entries);
    }

private:
    // One piece. This moves the place behind it.
    bool Add(size_t& place, bool canRepeat)
    {
        enum Kind : uint16_t
        {
            kAsTheyAre,
            kLine,
            kAgain,
        };
        if (place + 2 >= m_data.size())
        {
            return false;
        }
        const uint16_t kind = m_data[place++];
        const size_t length = m_data[place++];
        if (kind == kAsTheyAre)
        {
            const auto numbers = m_data.subspan(place, std::min(length, m_data.size() - place));
            m_entries.insert(m_entries.end(), numbers.begin(), numbers.end());
            place += numbers.size();
            return true;
        }
        if (kind == kLine)
        {
            const int from = m_entries.empty() ? 0 : m_entries.back();
            const int distance = m_data[place++] - from;
            for (size_t i = 1; i <= length; ++i)
            {
                m_entries.push_back(
                    static_cast<uint16_t>(from + distance * static_cast<int64_t>(i) / static_cast<int64_t>(length)));
            }
            return true;
        }
        if (kind != kAgain || !canRepeat || place + 1 >= m_data.size())
        {
            return false;
        }
        size_t source = (m_data[place] | size_t{m_data[place + 1]} << 16) / sizeof(uint16_t);
        place += 2;
        for (size_t i = 0; i < length && m_entries.size() < m_count; ++i)
        {
            if (!Add(source, false))
            {
                return false;
            }
        }
        return true;
    }

    const std::span<const uint16_t> m_data;
    const size_t m_count;
    size_t m_place = 0;
    std::vector<uint16_t> m_entries;
};

} // namespace

DicomFile::DicomFile(std::unique_ptr<InputStream> input) : m_input(std::move(input))
{
    m_size = avio_size(m_input->Context());
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_size <= 0);
    ReadHeader();
    ReadElements(m_size, 0, true);
    Check();
}

uint32_t DicomFile::Number(int bytes) const
{
    AVIOContext* const file = m_input->Context();
    if (bytes == 2)
    {
        return m_isLittleEndian ? avio_rl16(file) : avio_rb16(file);
    }
    return m_isLittleEndian ? avio_rl32(file) : avio_rb32(file);
}

// Old files have neither the name of the format nor what follows it, which is a list in the form that is always the
// same.
void DicomFile::ReadHeader()
{
    AVIOContext* const file = m_input->Context();
    avio_seek(file, kBeginning, SEEK_SET);
    if (avio_rl32(file) != MKTAG('D', 'I', 'C', 'M'))
    {
        avio_seek(file, 0, SEEK_SET);
    }
    std::string syntax;
    for (;;)
    {
        const int64_t place = avio_tell(file);
        if (avio_rl16(file) != kSyntax >> 16)
        {
            avio_seek(file, place, SEEK_SET);
            break;
        }
        avio_seek(file, place, SEEK_SET);
        const std::optional<Element> element = Next();
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !element);
        if (element->tag == kSyntax)
        {
            syntax = Text(*element);
        }
        avio_seek(file, element->place + element->length, SEEK_SET);
    }

    const auto coding =
        std::ranges::find_if(kCompressed, [&](const Syntax& each) { return syntax.starts_with(each.name); });
    m_picture.coding = coding != kCompressed.end() ? coding->coding : DicomCoding::Plain;
    if (syntax == kDeflatedSyntax)
    {
        InflateRest();
    }
    // The next element shows the rest, whatever the header says: the first groups have small numbers, and a letter is
    // no length.
    AVIOContext* const content = m_input->Context();
    const int64_t place = avio_tell(content);
    std::array<uint8_t, 6> element{};
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, avio_read(content, element.data(), 6) != 6);
    avio_seek(content, place, SEEK_SET);
    m_isLittleEndian = element[1] == 0;
    m_hasKinds = IsLetter(static_cast<char>(element[4])) && IsLetter(static_cast<char>(element[5]));
    m_picture.isLittleEndian = m_isLittleEndian && syntax != kBigEndianPictureSyntax;
}

// Everything behind the header may be compressed. That is rare, because it does not make the pictures much smaller.
void DicomFile::InflateRest()
{
    AVIOContext* const file = m_input->Context();
    std::vector<uint8_t> compressed(static_cast<size_t>(std::min<int64_t>(m_size - avio_tell(file), INT_MAX)));
    compressed.resize(
        static_cast<size_t>(std::max(avio_read(file, compressed.data(), static_cast<int>(compressed.size())), 0)));
    const std::vector<uint8_t> content = Inflate(compressed);
    wil::com_ptr<IStream> memory;
    memory.attach(SHCreateMemStream(content.data(), static_cast<UINT>(content.size())));
    THROW_IF_NULL_ALLOC(memory);
    m_input = InputStream::Create(memory.get());
    m_size = static_cast<int64_t>(content.size());
}

// Returns nothing at the end of the file.
std::optional<DicomFile::Element> DicomFile::Next()
{
    constexpr uint32_t kStructure = 0xfffe; // the group of what divides sequences
    AVIOContext* const file = m_input->Context();
    Element element;
    const uint32_t group = Number(2);
    element.tag = group << 16 | Number(2);
    const bool hasKind = m_hasKinds && group != kStructure;
    if (hasKind)
    {
        avio_read(file, reinterpret_cast<uint8_t*>(element.kind.data()), static_cast<int>(element.kind.size()));
        if (!IsLetter(element.kind[0]) || !IsLetter(element.kind[1])) // some programs forget it in between
        {
            avio_seek(file, -static_cast<int64_t>(element.kind.size()), SEEK_CUR);
            element.kind = {};
        }
    }
    const bool isShort = element.kind[0] != 0 && !HasLongLength(element.kind);
    if (element.kind[0] != 0 && !isShort)
    {
        avio_skip(file, 2);
    }
    element.length = Number(isShort ? 2 : 4);
    element.place = avio_tell(file);
    return avio_feof(file) ? std::nullopt : std::optional(element);
}

// Up to the picture, or to the end of the item of a sequence. What is not useful only has to be passed.
void DicomFile::ReadElements(int64_t end, int depth, bool isUseful)
{
    constexpr int kDeepest = 16;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, depth > kDeepest);
    AVIOContext* const file = m_input->Context();
    while (!m_isFound && avio_tell(file) < end)
    {
        const std::optional<Element> element = Next();
        if (!element || element->tag == kEndOfItem || element->tag == kEndOfSequence)
        {
            return;
        }
        const bool isPicture =
            element->tag == kPicture || element->tag == kRealPicture || element->tag == kLongRealPicture;
        if (isPicture && depth == 0)
        {
            FindPieces(*element);
            m_isFound = true;
        }
        else if (IsKind(element->kind, "SQ") || element->length == kUnknownLength || IsOneOf(element->tag, kSequences))
        {
            ReadSequence(*element, depth, isUseful);
        }
        else
        {
            if (isUseful)
            {
                Understand(*element);
            }
            avio_seek(file, element->place + element->length, SEEK_SET);
        }
    }
}

void DicomFile::ReadSequence(const Element& element, int depth, bool isUseful)
{
    AVIOContext* const file = m_input->Context();
    const bool isKnown = element.length != kUnknownLength;
    const int64_t end = isKnown ? element.place + element.length : m_size;
    const bool isWanted = isUseful && IsOneOf(element.tag, kSequences);
    if (isKnown && !isWanted)
    {
        avio_seek(file, end, SEEK_SET);
        return;
    }
    // Programs that do not know an element pass it on in the form without kinds.
    const auto restore = wil::scope_exit([this, table = m_table, hasKinds = m_hasKinds] {
        m_table = table;
        m_hasKinds = hasKinds;
    });
    m_table = element.tag == kMeaning      ? &m_picture.meaning
              : element.tag == kBrightness ? &m_picture.brightness
                                           : nullptr;
    m_hasKinds = m_hasKinds && !IsKind(element.kind, "UN");
    const int wanted = element.tag == kForEach ? m_picture.count / 2 : 0;
    for (int index = 0; avio_tell(file) < end; ++index)
    {
        const std::optional<Element> item = Next();
        if (!item || item->tag != kItem)
        {
            break;
        }
        const bool isItemKnown = item->length != kUnknownLength;
        const int64_t itemEnd = isItemKnown ? item->place + item->length : end;
        ReadElements(itemEnd, depth + 1, isWanted && index == wanted);
        if (isItemKnown)
        {
            avio_seek(file, itemEnd, SEEK_SET);
        }
    }
    if (isKnown)
    {
        avio_seek(file, end, SEEK_SET);
    }
}

std::vector<uint8_t> DicomFile::Bytes(const Element& element) const
{
    constexpr uint32_t kLongest = 1024 * 1024; // The longest table has 64K entries.
    std::vector<uint8_t> bytes(std::min(element.length, kLongest));
    AVIOContext* const file = m_input->Context();
    avio_seek(file, element.place, SEEK_SET);
    bytes.resize(static_cast<size_t>(std::max(avio_read(file, bytes.data(), static_cast<int>(bytes.size())), 0)));
    return bytes;
}

// Without the spaces and zeros that fill it up.
std::string DicomFile::Text(const Element& element) const
{
    const std::vector<uint8_t> bytes = Bytes(element);
    std::string text(bytes.begin(), bytes.end());
    const std::string_view fill(" \0", 2);
    text.erase(text.find_last_not_of(fill) + 1);
    text.erase(0, text.find_first_not_of(fill));
    return text;
}

// Decimal numbers as a text, divided by a backslash.
std::vector<double> DicomFile::Numbers(const Element& element) const
{
    const std::string text = Text(element);
    std::vector<double> numbers;
    for (size_t begin = 0; begin < text.size();)
    {
        const size_t end = std::min(text.find('\\', begin), text.size());
        const size_t digits = std::min(text.find_first_not_of(" +", begin), end);
        double number = 0;
        const std::errc error = std::from_chars(text.data() + digits, text.data() + end, number).ec;
        if (error != std::errc() || !std::isfinite(number))
        {
            break;
        }
        numbers.push_back(number);
        begin = end + 1;
    }
    return numbers;
}

int DicomFile::WholeNumber(const Element& element) const
{
    avio_seek(m_input->Context(), element.place, SEEK_SET);
    return element.length >= 2 ? static_cast<int>(Number(2)) : 0;
}

// Null if the element does not belong to a table.
DicomTable* DicomFile::TableOf(uint32_t tag) noexcept
{
    if (tag == kTableForm || tag == kTable)
    {
        return m_table;
    }
    for (const uint32_t first : {uint32_t{kPaletteForm}, uint32_t{kPalette}, uint32_t{kPaletteInPieces}})
    {
        if (tag >= first && tag < first + m_picture.palette.size())
        {
            return &m_picture.palette[tag - first];
        }
    }
    return nullptr;
}

void DicomFile::ReadTableForm(const Element& element, DicomTable& table) const
{
    if (element.length < 6)
    {
        return;
    }
    avio_seek(m_input->Context(), element.place, SEEK_SET);
    const uint32_t count = Number(2);
    const uint32_t first = Number(2);
    table.entries.assign(count == 0 ? 65536 : count, 0);
    table.first =
        m_picture.isSigned || IsKind(element.kind, "SS") ? static_cast<int16_t>(first) : static_cast<int>(first);
    table.bits = std::clamp(static_cast<int>(Number(2)), 1, 16);
}

void DicomFile::ReadTable(const Element& element, DicomTable& table) const
{
    const std::vector<uint8_t> bytes = Bytes(element);
    const bool isInPieces =
        element.tag >= kPaletteInPieces && element.tag < kPaletteInPieces + m_picture.palette.size();
    const bool isWide = isInPieces || bytes.size() >= 2 * table.entries.size();
    std::vector<uint16_t> numbers(bytes.size() / (isWide ? 2 : 1));
    for (size_t i = 0; i < numbers.size(); ++i)
    {
        numbers[i] = !isWide            ? bytes[i]
                     : m_isLittleEndian ? AV_RL16(bytes.data() + 2 * i)
                                        : AV_RB16(bytes.data() + 2 * i);
    }
    const size_t count = table.entries.size();
    numbers.resize(isInPieces ? numbers.size() : count);
    table.entries = isInPieces ? TableBuilder(numbers, count).Build() : std::move(numbers);
}

void DicomFile::Understand(const Element& element)
{
    DicomPicture& picture = m_picture;
    const auto first = [&](double otherwise) {
        const std::vector<double> numbers = Numbers(element);
        return numbers.empty() ? otherwise : numbers.front();
    };
    const auto readSize = [&] {
        const std::vector<double> numbers = Numbers(element);
        if (numbers.size() >= 2 && numbers[0] > 0 && numbers[1] > 0)
        {
            picture.pixelSize = {numbers[0], numbers[1]};
        }
    };
    switch (element.tag)
    {
    case kChannels:
        picture.channels = WholeNumber(element);
        break;
    case kColors:
        picture.colors = Text(element);
        break;
    case kPlanes:
        picture.isPlanar = WholeNumber(element) == 1;
        break;
    case kCount:
        picture.count = static_cast<int>(std::clamp(first(1), 1.0, double{INT_MAX}));
        break;
    case kHeight:
        picture.height = WholeNumber(element);
        break;
    case kWidth:
        picture.width = WholeNumber(element);
        break;
    case kSensorSpacing:
    case kSpacing:
    case kAspect:
        readSize();
        break;
    case kAllocated:
        picture.allocatedBits = WholeNumber(element);
        break;
    case kStored:
        picture.storedBits = WholeNumber(element);
        break;
    case kHighest:
        picture.highestBit = WholeNumber(element);
        break;
    case kSign:
        picture.isSigned = WholeNumber(element) == 1;
        break;
    case kPadding:
        picture.padding = picture.isSigned ? static_cast<int16_t>(WholeNumber(element)) : WholeNumber(element);
        break;
    case kMiddle:
        picture.middle = first(0);
        break;
    case kRange:
        picture.range = first(0);
        break;
    case kIntercept:
        picture.intercept = first(0);
        break;
    case kSlope:
        picture.slope = first(1);
        break;
    case kProfile:
        picture.profile = Bytes(element);
        break;
    default:
        if (DicomTable* const table = TableOf(element.tag))
        {
            const bool isForm = element.tag != kTable && element.tag < kPalette;
            isForm ? ReadTableForm(element, *table) : ReadTable(element, *table);
        }
        break;
    }
}

void DicomFile::FindPieces(const Element& element)
{
    constexpr size_t kMostPieces = 1'000'000;
    AVIOContext* const file = m_input->Context();
    m_picture.isReal = element.tag != kPicture;
    m_isSwapped = !m_isLittleEndian && m_picture.allocatedBits <= 8 && IsKind(element.kind, "OW");
    if (element.length != kUnknownLength)
    {
        m_picture.coding = DicomCoding::Plain;
        m_pieces.push_back({element.place, element.length});
        return;
    }
    // The first item says where in the others every picture begins, or nothing.
    const std::optional<Element> table = Next();
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !table || table->tag != kItem);
    for (uint32_t i = 0; i < std::min<uint32_t>(table->length / 4, INT16_MAX); ++i)
    {
        m_offsets.push_back(Number(4));
    }
    avio_seek(file, table->place + table->length, SEEK_SET);
    while (m_pieces.size() < kMostPieces)
    {
        const std::optional<Element> piece = Next();
        if (!piece || piece->tag != kItem)
        {
            break;
        }
        m_pieces.push_back({piece->place, piece->length});
        avio_seek(file, piece->place + piece->length, SEEK_SET);
    }
}

void DicomFile::Check()
{
    DicomPicture& picture = m_picture;
    constexpr int kDepths[] = {1, 8, 16, 32, 64};
    constexpr int64_t kMostNumbers = int64_t{1} << 27; // Mammograms have a sixth of that.
    const bool isKnown = std::ranges::find(kDepths, picture.allocatedBits) != std::end(kDepths);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_pieces.empty() || picture.width < 1 || picture.height < 1);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, picture.channels < 1 || picture.channels > 4 || !isKnown);
    THROW_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE,
                int64_t{1} * picture.width * picture.height * picture.channels > kMostNumbers);
    if (picture.storedBits < 1 || picture.storedBits > picture.allocatedBits)
    {
        picture.storedBits = picture.allocatedBits;
    }
    if (picture.highestBit < picture.storedBits - 1 || picture.highestBit >= picture.allocatedBits)
    {
        picture.highestBit = picture.storedBits - 1;
    }
}

// The pieces of a compressed picture. If the file does not say where each begins, it mostly has one piece for each.
std::vector<DicomFile::Piece> DicomFile::PiecesOf(int number) const
{
    constexpr int64_t kPieceHeader = 8;
    const auto index = static_cast<size_t>(number);
    const auto count = static_cast<size_t>(m_picture.count);
    if (count > 1 && m_offsets.size() == count)
    {
        const int64_t first = m_pieces.front().place;
        const int64_t begin = first + m_offsets[index];
        const int64_t end = index + 1 < count ? first + m_offsets[index + 1] : INT64_MAX - kPieceHeader;
        std::vector<Piece> pieces;
        std::ranges::copy_if(m_pieces, std::back_inserter(pieces),
                             [&](const Piece& piece) { return piece.place >= begin && piece.place < end; });
        if (!pieces.empty())
        {
            return pieces;
        }
    }
    return count > 1 && m_pieces.size() == count ? std::vector{m_pieces[index]} : m_pieces;
}

// Pictures with one bit per pixel follow each other without a gap, also in the middle of a byte. This gives whole words
// of two bytes, and tells which bit of them is the first.
DicomFile::Piece DicomFile::PlainPiece(int number, int& firstBit) const
{
    constexpr int kWord = 16;
    const bool isHalved = m_picture.HasHalfColors();
    const int64_t bits =
        int64_t{m_picture.width} * m_picture.height * (isHalved ? 2 : m_picture.channels) * m_picture.allocatedBits;
    const int64_t begin = bits * number / kWord * 2;
    firstBit = static_cast<int>(bits * number % kWord);
    const int64_t size = (firstBit + bits + kWord - 1) / kWord * 2;
    const Piece& all = m_pieces.front();
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size > INT_MAX || begin >= all.size);
    return {all.place + begin, static_cast<uint32_t>(std::min(size, all.size - begin))};
}

std::vector<uint8_t> DicomFile::Read(int number) const
{
    int firstBit = 0;
    const bool isPlain = m_picture.coding == DicomCoding::Plain;
    AVIOContext* const file = m_input->Context();
    std::vector<uint8_t> data;
    for (const Piece& piece : isPlain ? std::vector{PlainPiece(number, firstBit)} : PiecesOf(number))
    {
        const size_t begin = data.size();
        const int64_t size = std::min<int64_t>(piece.size, m_size - piece.place);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size <= 0 || static_cast<int64_t>(begin) + size > INT_MAX);
        data.resize(begin + static_cast<size_t>(size));
        avio_seek(file, piece.place, SEEK_SET);
        const int read = avio_read(file, data.data() + begin, static_cast<int>(size));
        data.resize(begin + static_cast<size_t>(std::max(read, 0))); // the end may be missing
    }
    if (m_picture.coding == DicomCoding::Deflated)
    {
        return Inflate(data);
    }
    for (size_t i = 0; m_isSwapped && i + 1 < data.size(); i += 2)
    {
        std::swap(data[i], data[i + 1]);
    }
    if (firstBit == 0)
    {
        return data;
    }
    data.erase(data.begin(), data.begin() + std::min<ptrdiff_t>(firstBit / 8, std::ssize(data)));
    for (size_t i = 0; i < data.size(); ++i)
    {
        const int next = i + 1 < data.size() ? data[i + 1] : 0;
        data[i] = static_cast<uint8_t>((data[i] | next << 8) >> firstBit % 8);
    }
    return data;
}

} // namespace lc
