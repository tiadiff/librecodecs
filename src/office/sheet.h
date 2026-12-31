#pragma once

// A table with cells, whichever program has made it, and how its beginning looks.

#include "office/letters.h"
#include "office/number_format.h"

#include <map>

namespace lc
{

// Counted from 0
struct CellPlace
{
    int row = 0;
    int column = 0;

    auto operator<=>(const CellPlace&) const = default;
};

struct CellArea
{
    CellPlace first;
    CellPlace last;

    bool Has(const CellPlace& place) const noexcept
    {
        return place.row >= first.row && place.row <= last.row && place.column >= first.column &&
               place.column <= last.column;
    }
};

struct CellLook
{
    enum class Across : uint8_t
    {
        Usual, // numbers at the right, and letters at the left
        Left,
        Middle,
        Right,
    };
    enum class Down : uint8_t
    {
        Bottom,
        Middle,
        Top,
    };
    Letters letters;
    uint32_t paper = 0;
    std::array<Pen, 4> edges; // left, top, right and bottom
    std::string format = "General";
    Across across = Across::Usual;
    Down down = Down::Bottom;
    bool isWrapped = false;
    int indent = 0;
    float turned = 0; // in degrees, clockwise
};

struct SheetCell
{
    enum class Kind : uint8_t
    {
        Nothing,
        Number,
        Text,
        Truth, // or an error, which are both in the middle
    };
    struct Part // of a text, that may have letters of its own
    {
        std::wstring text;
        std::optional<Letters> letters;
    };
    Kind kind = Kind::Nothing;
    double number = 0;
    std::vector<Part> parts;
    size_t look = 0; // its number in the list of the table
};

// A picture or a chart above the cells
struct SheetDrawing
{
    struct Corner
    {
        int column = 0;
        int row = 0;
        float x = 0; // in points
        float y = 0;
        float shareX = 0; // of the column, and of the row
        float shareY = 0;
    };
    Corner first;
    Corner last;
    std::optional<D2D1_SIZE_F> size; // Then the last corner says nothing.
    std::function<void(PrintedPage& page, const Frame& frame)> draw;
};

struct Sheet
{
    struct Length
    {
        std::optional<float> points; // as high as what is in it otherwise
        bool isHidden = false;
    };
    // A part that has colours of its own
    struct StyledArea
    {
        CellArea area;
        uint32_t color = 0;
        bool hasTitles = true;
        bool isStrong = false; // The titles are on a dark background.
        bool hasStripes = true;
        bool isColored = false; // also between the stripes
    };

    static constexpr int kMostRows = 200; // that could be seen
    static constexpr int kMostColumns = 100;

    std::map<CellPlace, SheetCell> cells;
    std::vector<CellLook> looks;
    std::vector<CellArea> merged;
    std::vector<StyledArea> styled;
    std::map<int, Length> columns;
    std::map<int, Length> rows;
    std::vector<SheetDrawing> drawings;
    float usualWidth = 48;
    float usualHeight = 15;
    bool hasGrid = true;
    bool hasTitles = true; // the letters above and the numbers beside
    bool isFrom1904 = false;
};

// The colours that every table has if it does not say anything else. They have numbers.
uint32_t UsualColor(int index, uint32_t usual) noexcept;

// Light becomes closer to white if the number is above 0, and dark to black if it is below.
uint32_t ChangeTint(uint32_t color, float tint) noexcept;

// So many letters of the usual font, in points
float WidthOfColumn(float letters, const Letters& usual, Typesetter& typesetter);

// The drawings are asked only now, so what they need has to be still there.
std::unique_ptr<PrintedPage> DrawSheet(const Sheet& sheet, Typesetter& typesetter);

} // namespace lc
