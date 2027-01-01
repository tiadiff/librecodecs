#pragma once

// Puts paragraphs and tables one below the other, and goes on in the next column if one is full.

#include "office/letters.h"

namespace lc
{

struct Block;

// The four sides of something, in the order left, top, right and bottom
template <typename Value>
using Sides = std::array<Value, 4>;

struct Cell
{
    std::vector<Block> blocks;
    int columns = 1;          // how many it covers
    bool isContinued = false; // It belongs to the one above.
    uint32_t paper = 0;
    Sides<Pen> edges;
    Sides<float> margins = {5.4f, 0, 5.4f, 0};
    Side side = Side::Left; // at the top, in the middle, or at the bottom
};

struct Row
{
    std::vector<Cell> cells;
    int skipped = 0; // columns in front of the first cell
    float height = 0;
    bool isExact = false;
};

struct Table
{
    std::vector<float> columns; // how wide they are
    std::vector<Row> rows;
    float left = 0;
    Side side = Side::Left;
};

// A picture or something else that has a place of its own
struct Floating
{
    enum class From : uint8_t
    {
        Page,
        Margins,
        Text, // the column, or the paragraph
    };
    struct Place
    {
        From from = From::Text;
        std::optional<Side> side; // of what it is measured from. Otherwise, the distance counts.
        float distance = 0;

        bool operator==(const Place& other) const = default;
    };
    enum class Text : uint8_t
    {
        IsBelowOrAbove, // on the paper, because both do not see each other
        GoesAround,
        HasNoSpaceBeside,
    };

    std::function<void(PrintedPage& page, float left, float top)> draw;
    float width = 0;
    float height = 0;
    Place across;
    Place down;
    Text text = Text::IsBelowOrAbove;
    bool isBehind = false;
    Sides<float> margins{}; // how far the letters stay away
};

// One of both, a paragraph or a table
struct Block
{
    std::optional<Paragraph> paragraph;
    std::unique_ptr<Table> table;

    // Of a paragraph
    uint32_t paper = 0;
    Sides<Pen> edges;
    Sides<float> distances{}; // of the edges from the letters
    std::string style;
    bool isCloseToSame = false; // no space between those with the same style
    bool beginsPage = false;
    std::vector<Floating> floats;
};

class Flow
{
public:
    static constexpr float kEndless = 1e6f;

    // For something that has no pages, such as a cell
    Flow(Typesetter& typesetter, float width, float height = kEndless);
    // Between these places on a page
    Flow(Typesetter& typesetter, const Frame& page, const Frame& margins, float top, float bottom);

    // Goes on with columns next to each other, below what is already there.
    void UseColumns(std::vector<std::pair<float, float>> columns);

    // Returns false when the page is full. The blocks have to stay until everything is drawn.
    bool Put(std::span<const Block> blocks);

    // How far down it goes
    float Bottom() const noexcept { return m_lowest; }
    // How far to the right it goes
    float Width() const noexcept { return m_width; }
    // How much width is enough for the longest line and the widest table
    float Enough() const noexcept { return m_enough; }
    // Of all notes to which somebody refers here
    const std::vector<int>& Notes() const noexcept { return m_notes; }
    void Draw(PrintedPage& page, float left, float top) const;

private:
    using Thing = std::function<void(PrintedPage& page, float left, float top)>;
    enum class Layer : uint8_t
    {
        Behind,
        Text,
        Above,
        Count,
    };
    struct Obstacle
    {
        Frame frame;
        bool isWide = false; // Nothing can be beside it.
    };

    std::pair<float, float> SpaceAt(float top, float height) const noexcept;
    void Put(const Floating& floating);
    bool PutParagraph(const Block& block, const Block* previous, const Block* next);
    void DrawAround(const Block& block, float top, float bottom, bool isFirst, bool isLast);
    bool PutTable(const Table& table);
    bool NextColumn() noexcept;
    void Add(Layer layer, Thing thing) { m_things[static_cast<size_t>(layer)].push_back(std::move(thing)); }
    void MoveTo(float top) noexcept;

    Typesetter& m_typesetter;
    Frame m_page;
    Frame m_margins;
    std::vector<std::pair<float, float>> m_columns; // from where to where
    size_t m_column = 0;
    float m_begin = 0;  // of the columns
    float m_bottom = 0; // of all of them
    float m_top = 0;    // where the next thing is
    float m_lowest = 0;
    float m_width = 0;
    float m_enough = 0;
    float m_space = 0; // after the last paragraph
    bool m_isSpaceAutomatic = false;
    std::vector<int> m_notes;
    std::vector<Obstacle> m_obstacles;
    std::array<std::vector<Thing>, static_cast<size_t>(Layer::Count)> m_things;
};

// A text with a place of its own, for example in a frame
class LaidText
{
public:
    LaidText(Typesetter& typesetter, std::vector<Block> blocks, float width);

    float Width() const noexcept { return m_flow->Width(); } // to the end of the longest line
    float Enough() const noexcept { return m_flow->Enough(); }
    float Height() const noexcept { return m_flow->Bottom(); }
    void Draw(PrintedPage& page, float left, float top) const { m_flow->Draw(page, left, top); }
    // At its top, in its middle, or at its bottom
    void Draw(PrintedPage& page, const Frame& frame, Side side) const;

private:
    std::shared_ptr<const std::vector<Block>> m_blocks;
    std::shared_ptr<Flow> m_flow;
};

// Draws a text that has to end there, and below it the notes to which it refers. They leave less space for it.
void DrawWithNotes(PrintedPage& page, Typesetter& typesetter, const Frame& margins, float top, float bottom,
                   const std::function<std::unique_ptr<Flow>(float bottom)>& lay,
                   const std::function<std::vector<Block>(const std::vector<int>& notes)>& read);

} // namespace lc
