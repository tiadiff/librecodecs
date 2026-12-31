#pragma once

// Puts letters into lines: finds the fonts, breaks the lines, and says how high they become. All lengths are points.

#include "office/page.h"

#include <map>

namespace lc
{

// How letters look
struct Letters
{
    std::wstring font = L"Times New Roman";
    std::wstring eastern; // for Chinese, Japanese and Korean, if that is another one
    float size = 10;
    uint32_t color = 0xff000000;
    uint32_t marker = 0; // the colour behind them
    bool isBold = false;
    bool isItalic = false;
    bool isUnderlined = false;
    bool isStruck = false;
    bool isCapital = false;
    bool isSmallCapital = false;
    bool isRightToLeft = false;
    float raised = 0;  // how far above the line, in shares of the size
    float smaller = 1; // for those above and below the line
    float between = 0; // more space after each of them
};

// Letters that follow one after the other and look the same. A tab is a tab, and '\n' ends a line.
struct Piece
{
    std::wstring text;
    Letters letters;
    // If it is a picture or something like that, there is no text.
    std::function<void(PrintedPage& page, float left, float top)> draw;
    float width = 0;
    float height = 0;
    int note = 0; // the number of the note to which it refers
};

// Where something is between two edges. If it is a paragraph, the left one is where people begin to read.
enum class Side : uint8_t
{
    Left,
    Middle,
    Right,
    Both,
};

struct Tab
{
    float place = 0;
    Side side = Side::Left;
    wchar_t leader = 0; // what fills the space before
};

struct LineHeight
{
    enum class Kind : uint8_t
    {
        Times, // as high as the letters are
        AtLeast,
        Exactly,
    };
    Kind kind = Kind::Times;
    float value = 1;
};

struct Paragraph
{
    std::vector<Piece> pieces;
    Letters end; // An empty paragraph is as high as these.
    Side side = Side::Left;
    float left = 0;
    float right = 0;
    float first = 0; // how much farther to the right the first line begins
    float before = 0;
    float after = 0;
    bool isBeforeAutomatic = false; // Then only the larger one of two spaces counts.
    bool isAfterAutomatic = false;
    LineHeight lineHeight;
    float grid = 0; // In many documents from Asia, all lines have the same distance.
    std::vector<Tab> tabs;
    float usualTab = 36;
    bool isRightToLeft = false;
    bool isWrapped = true;
};

struct Line
{
    struct Part
    {
        const Piece* piece = nullptr;
        wil::com_ptr<IDWriteTextLayout> letters; // null if the piece draws itself
        std::vector<UINT32> spaces;              // where they are in the text
        uint32_t color = 0;
        float left = 0;
        float width = 0;
        float above = 0; // how far it goes up from the line
        float raised = 0;
    };
    std::vector<Part> parts;
    float top = 0; // from the beginning of the paragraph
    float left = 0;
    float width = 0; // without spaces at the end
    float above = 0; // where the letters stand, from its top
    float height = 0;
};

class Typesetter
{
public:
    // From where to where a line can go, if it is so far below the beginning of the paragraph, and so high. If that is
    // too narrow, it goes farther down.
    using Space = std::function<std::pair<float, float>(float top, float height)>;

    Typesetter();

    // The paragraph has to stay as long as the lines are used. The width is that of the column.
    std::vector<Line> Set(const Paragraph& paragraph, float width, const Space& space = {});
    static void Draw(PrintedPage& page, const Line& line, float left, float top);
    // Makes the letters as large as the frame, even if they become too wide or too high.
    void DrawStretched(PrintedPage& page, std::wstring_view text, const Letters& letters, const Frame& frame);

    // How wide a text is in one line
    float WidthOf(std::wstring_view text, const Letters& letters);
    // Of a line
    float HeightOf(const Letters& letters);

private:
    struct Font
    {
        std::wstring family;
        int weight = 400;
        int stretch = 5;
        // If it stands for another one. All of these are shares of the size.
        float size = 1;
        float above = 0; // 0 if the line is as high as its own letters want
        float below = 0;
        float space = 0; // more between two words
    };
    struct Height
    {
        float above = 0;
        float below = 0;
        float drawnAbove = 0; // of the letters that are really there
    };
    class LineBreaker;

    std::optional<Font> FindOld(const std::wstring& name) const;
    const Font& Find(const std::wstring& name);
    wil::com_ptr<IDWriteTextLayout> Lay(std::wstring_view text, const Letters& letters);
    // The text is a part of that in the layout.
    void Style(IDWriteTextLayout& layout, const Letters& letters, std::wstring_view text, UINT32 begin);
    Height Measure(IDWriteTextLayout& layout, const Letters& letters);

    wil::com_ptr<IDWriteFactory> m_factory;
    wil::com_ptr<IDWriteFontCollection> m_fonts;
    wil::com_ptr<IDWriteGdiInterop> m_oldNames;
    std::map<std::wstring, Font, std::less<>> m_known;
};

} // namespace lc
