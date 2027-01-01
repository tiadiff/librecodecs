#pragma once

// What the tables of Excel have in common that are archives (.xlsx and .xlsb). The cells are written in different ways,
// but the colours, and everything that is above the cells, are described in the same language.

#include "office/shapes.h"
#include "office/sheet.h"

#include <deque>

namespace lc
{

// The colours of the theme have numbers.
uint32_t ColorOfTheme(int index, const Theme& theme) noexcept;

// A part of the table that has a style with a name, such as "TableStyleMedium2". Nothing if somebody has made it.
std::optional<Sheet::StyledArea> StyleOfTable(std::string_view name, const Theme& theme) noexcept;

// Pictures, shapes and charts
class SheetDrawings
{
public:
    SheetDrawings(const ZipFile& archive, const Theme& theme, Typesetter& typesetter);

    // Adds all of them to a table. This has to stay until the table is drawn.
    void Read(std::string file, Sheet& sheet);

private:
    void DrawItems(PrintedPage& page, const Xml& anchor, const Artist& artist, const Frame& frame);
    void DrawText(PrintedPage& page, const Xml& body, const Frame& frame, const Xml& style);

    const ZipFile& m_archive;
    const Theme& m_theme;
    Typesetter& m_typesetter;
    std::deque<Part> m_parts; // They stay where they are.
};

} // namespace lc
