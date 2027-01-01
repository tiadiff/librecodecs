#pragma once

// The paper of a diagram: boxes, texts, and lines from one to another. It becomes as large as what is on it. All
// lengths are points, and y goes down.

#include "office/flow.h"

#include <map>

namespace lc
{

// What is at the end of a line
enum class Tip : uint8_t
{
    None,
    Arrow,
    HollowArrow,
    TwoLines, // an arrow without a back
    Circle,
    HollowCircle,
    Diamond,
    HollowDiamond,
    Bar,
    Fork, // It says that there are many.
};

struct Connection
{
    enum class Corners : uint8_t
    {
        Sharp,
        Round,
        Curved, // The corners only attract the line.
    };
    std::vector<D2D1_POINT_2F> places;
    Pen pen;
    Corners corners = Corners::Sharp;
    Tip first = Tip::None;
    Tip last = Tip::None;
};

struct BoxLook
{
    std::string outline = "rect";              // as Office calls it
    std::map<std::string_view, float> numbers; // which change the outline
    Paint paint;
    Pen pen;
    float angle = 0; // in degrees, to the right
    // Before that, it can be turned by so many quarters. The frame is that of the result.
    int quarters = 0;
};

struct TextPlace
{
    Frame frame;
    Side across = Side::Middle; // of the frame. The lines have sides of their own.
    Side down = Side::Middle;
    uint32_t paper = 0; // behind the letters
    float angle = 0;    // around the middle of the frame
    bool isWrapped = true;
};

class Canvas
{
public:
    // In so much space
    using TextMaker = std::function<std::vector<Block>(float width)>;
    // No line should be thinner.
    using Draw = std::function<void(PrintedPage& page, float thinnest)>;

    // Everything is above what was there before.
    void AddBox(const Frame& frame, const BoxLook& look);
    void AddOutline(Outline outline, const Paint& paint, const Pen& pen, const D2D1::Matrix3x2F& turn);
    void AddConnection(Connection connection);
    // It is made twice if it is not wrapped, to find out how wide it is.
    void AddText(const TextMaker& make, const TextPlace& place);
    void AddPicture(std::shared_ptr<const Picture> picture, const Frame& frame, float angle = 0, float opacity = 1);
    void Add(const Frame& around, Draw draw);

    bool IsEmpty() const noexcept { return m_things.empty(); }
    Typesetter& Letters() noexcept { return m_typesetter; }
    // Throws when there is nothing on it.
    std::unique_ptr<PictureReader> Finish(uint32_t paper = 0xffffffff);

private:
    struct Thing
    {
        Frame around;
        Draw draw;
    };

    Typesetter m_typesetter;
    std::vector<Thing> m_things;
};

// Where the way from the middle of a box to a place outside of it leaves the box
D2D1_POINT_2F LeaveBox(const Frame& frame, std::string_view outline, D2D1_POINT_2F outside) noexcept;
// Lines of plain text, one for each
std::vector<Block> MakeLines(std::wstring_view text, const Letters& letters, Side side);

} // namespace lc
