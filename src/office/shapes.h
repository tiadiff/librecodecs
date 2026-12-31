#pragma once

// Shapes, colours and pictures as all programs of Office describe them, in a language called DrawingML.

#include "office/package.h"
#include "office/page.h"

namespace lc
{

// The colours and fonts of a document, which have names
class Theme
{
public:
    Theme() = default;
    explicit Theme(Part part);

    // Such as "accent1". Some documents call it differently, and tell so.
    uint32_t ColorOf(std::string_view name) const noexcept;
    void CallColors(const Xml& names);
    std::wstring Font(bool isForTitles, bool isEastern = false) const;
    // What shapes of a certain style have in common
    const Xml& Style(std::string_view list, size_t number) const noexcept;
    const Part& Where() const noexcept { return *m_part; }
    bool IsNothing() const noexcept { return !m_part; }

private:
    std::shared_ptr<const Part> m_part;
    std::map<std::string, uint32_t, std::less<>> m_colors;
    std::map<std::string, std::string, std::less<>> m_names;
};

// Lengths are written in units of which an inch has 914400.
float FromUnits(std::string_view text) noexcept;

// The colour that is described in this element, like 0xaarrggbb. 0 if there is none. Styles leave it to the shape,
// whose colour is the third one.
uint32_t ReadColor(const Xml& element, const Theme& theme, uint32_t own = 0);

struct Artist // everything that is needed to draw something
{
    const ZipFile& archive;
    const Part& part;
    const Theme& theme;
};

// Null if it cannot be opened. The longer side does not have to be longer than this.
std::shared_ptr<const Picture> LoadPicture(const ZipFile& archive, const std::string& name, int enough = 1600) noexcept;
std::shared_ptr<const Picture> LoadPicture(const std::vector<uint8_t>& file, int enough) noexcept;
// The same for an address that contains the whole picture, such as "data:image/png;base64,..."
std::shared_ptr<const Picture> LoadInside(std::string_view address, int enough = 1600) noexcept;

// Nothing if it is no way to fill something. If it says that nothing is there, that is something.
std::optional<Paint> ReadFill(const Xml& fill, const Artist& artist, uint32_t own = 0);
// The same for the first one in this element
std::optional<Paint> ReadPaint(const Xml& element, const Artist& artist, uint32_t own = 0);
// A style of the theme, to which an element with a number and a colour refers
std::optional<Paint> ReadPaintOfTheme(const Xml& reference, const Artist& artist);
std::optional<Pen> ReadPen(const Xml& line, const Artist& artist, uint32_t own = 0);

// What a shape looks like. The style belongs to it, and says what is missing.
struct Shape
{
    Outline outline;
    Paint paint;
    Pen pen;
    bool isOpen = false; // a line
    Frame text;          // where letters have space in it
};
Shape ReadShape(const Xml& properties, const Xml& style, const Artist& artist, const Frame& frame);

// A picture with a part of it, and whatever is around it. The element is called pic, whichever program it is.
void DrawPicture(PrintedPage& page, const Xml& picture, const Artist& artist, const Frame& frame);

// Turns everything that comes after it around the middle of the frame, as an element called xfrm says.
PrintedPage::Matrix TurnAround(const Xml& place, const Frame& frame, const PrintedPage::Matrix& outside);

} // namespace lc
