#pragma once

// Drawings and pictures in documents of Office 97 to 2003, which are records in other records.

#include "office/flow.h"

#include <map>

namespace lc
{

struct OldRecord
{
    int instance = 0;
    uint16_t kind = 0;
    bool isContainer = false;
    std::span<const uint8_t> data;
};
// One after the other, as long as they are not damaged
std::vector<OldRecord> ReadOldRecords(std::span<const uint8_t> records);
// The first one of this kind, or one without anything
OldRecord FindOldRecord(std::span<const uint8_t> records, uint16_t kind);

// The first one in these records, or in a metafile. Null if there is none that can be opened.
std::shared_ptr<const Picture> FindOldPicture(std::span<const uint8_t> records) noexcept;
// Makes a file out of a bitmap that has been without the beginning of one.
std::vector<uint8_t> AddBitmapHeader(std::span<const uint8_t> bitmap);

// A shape, which is described by a list of values. All of them have numbers.
struct OldShape
{
    enum Value : int
    {
        kTurn = 0x004,
        kCropTop = 0x100, // and then at the bottom, left and right
        kPicture = 0x104,
        kText = 0x080,
        kTextLeft = 0x081, // and then above, right and below
        kTextWrap = 0x085,
        kTextSide = 0x087,
        kTextDirection = 0x088,
        kWords = 0x0c0, // of WordArt
        kWordsFont = 0x0c5,
        kWordsSwitches = 0x0ff,
        kSpaceLeft = 0x140, // and then the top, the right and the bottom of what the places in it mean
        kPathKind = 0x144,
        kPlaces = 0x145,
        kSteps = 0x146,
        kFirstNumber = 0x147, // of those that change its outline
        kFillKind = 0x180,
        kFillColor = 0x181,
        kFillOpacity = 0x182,
        kFillOther = 0x183, // the second colour
        kFillPicture = 0x186,
        kFillAngle = 0x18b,
        kFillFocus = 0x18c,
        kFillColors = 0x197,
        kFillSwitches = 0x1bf,
        kLineColor = 0x1c0,
        kLineOpacity = 0x1c1,
        kLineWidth = 0x1cb,
        kLineDashes = 0x1ce,
        kLineBegin = 0x1d0,
        kLineEnd = 0x1d1,
        kLineSwitches = 0x1ff,
        kMaster = 0x301,     // the shape that says how this one looks
        kMarginLeft = 0x384, // and then above, right and below
        kGroupSwitches = 0x3bf,
    };
    int kind = 0;
    bool isMirrored = false;
    bool isUpsideDown = false;
    std::map<int, uint32_t> values;
    std::map<int, std::vector<uint8_t>> lists; // of those that do not fit into a number

    uint32_t Get(int value, uint32_t usual = 0) const;
    float Share(int value, float usual) const; // of 65536
    // Several of them are in one value, which also says for each of them whether it counts.
    bool IsOn(int switches, uint32_t bit, bool usual) const;
    Sides<float> Margins() const; // how far the letters around it stay away
    // Adds everything that this one does not say itself.
    void TakeFrom(const OldShape& other);
};
// From everything that is in the record of the shape
OldShape ReadOldShape(std::span<const uint8_t> records);

// Whatever a shape refers to. Everything can be missing.
struct OldArtist
{
    std::function<uint32_t(uint32_t number)> colorOf; // 0 if there is none
    std::function<std::shared_ptr<const Picture>(uint32_t number)> pictureOf;
    Typesetter* typesetter = nullptr; // for WordArt
};
uint32_t ReadOldColor(const OldShape& shape, int value, uint32_t usual, const OldArtist& artist);
Paint ReadOldPaint(const OldShape& shape, const OldArtist& artist);
void DrawOldShape(PrintedPage& page, const OldShape& shape, const Frame& frame, const OldArtist& artist);
// Where the letters in it are, and whether they are above, in the middle, or below
std::pair<Frame, Side> FindOldText(const OldShape& shape, const Frame& frame);
// Turns everything that comes after it like the shape, and returns its frame before that. Letters are never mirrored.
Frame TurnLikeOldShape(PrintedPage& page, const OldShape& shape, const Frame& place, bool isForLetters);

// All shapes that are not between the letters of a document
class OldDrawings
{
public:
    // Writes what is in a shape. The place is still that of the whole shape.
    using WriteText = std::function<void(PrintedPage& page, const OldShape& shape, std::span<const uint8_t> records,
                                         const Frame& frame)>;

    // Adds what a shape does not say itself.
    using Complete = std::function<void(OldShape& shape, std::span<const uint8_t> records)>;

    OldDrawings() = default;
    // It finds pictures itself.
    OldDrawings(OldArtist artist, WriteText writeText, Complete complete = {});

    // The pictures are somewhere in this file. All of these spans have to stay.
    void UseFile(std::span<const uint8_t> file) noexcept { m_file = file; }
    void Add(std::span<const uint8_t> records) { Collect(records, 0); }
    // Those of a document of Word
    void AddDocument(std::span<const uint8_t> records);
    // The number of every shape in a table, and a record that says where it is
    const std::vector<std::pair<uint32_t, std::span<const uint8_t>>>& Places() const noexcept { return m_places; }
    std::shared_ptr<const Picture> PictureOf(uint32_t number) const;
    OldArtist Artist() const;
    // Without anything if there is no such shape, or if it is a group
    OldShape Read(uint32_t shape) const;

    // Every shape has a number.
    void Draw(PrintedPage& page, uint32_t shape, const Frame& frame) const;
    // The same for its records
    void DrawShape(PrintedPage& page, std::span<const uint8_t> records, const Frame& frame) const;
    void DrawGroup(PrintedPage& page, std::span<const uint8_t> records, const Frame& whole, int depth = 0) const;

private:
    void Collect(std::span<const uint8_t> records, int depth);

    std::span<const uint8_t> m_file;
    OldArtist m_artist;
    WriteText m_writeText;
    Complete m_complete;
    std::map<uint32_t, std::span<const uint8_t>> m_shapes;
    std::map<uint32_t, std::span<const uint8_t>> m_groups;
    std::vector<std::pair<uint32_t, std::span<const uint8_t>>> m_places;
    std::vector<std::span<const uint8_t>> m_pictures;
};

} // namespace lc
