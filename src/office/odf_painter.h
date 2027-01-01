#pragma once

// Reads what OpenDocument files have in common, and draws it: texts, tables, pictures and shapes. They can all be in
// each other.

#include "office/chart.h"
#include "office/odf_styles.h"
#include "office/shapes.h"

#include <set>

namespace lc
{

class OdfPainter
{
public:
    // What counts for a text if it says nothing itself
    struct Around
    {
        const OdfStyles* styles = nullptr;
        Format usual;
        uint32_t paper = 0;       // behind it
        float width = 468;        // of the column
        std::string_view outline; // In presentations, every level of a list has a style of its own, called like this.
        int depth = 0;            // in how many other things it is
    };

    // Without an archive, everything is in the text itself.
    OdfPainter(const ZipFile* archive, Typesetter& typesetter) : m_archive(archive), m_typesetter(typesetter) {}

    // Paragraphs, lists and tables, until the first page is full
    void ReadBlocks(const Xml& parent, const Around& around, std::vector<Block>& blocks)
    {
        ReadItems(parent.Items(), around, blocks);
    }
    void ReadItems(std::span<const Xml> items, const Around& around, std::vector<Block>& blocks);
    bool IsFull() const noexcept { return m_isFull; }
    // What is above and below the text of every page is read in between.
    bool SetFull(bool isFull) noexcept { return std::exchange(m_isFull, isFull); }
    void BeginPage() noexcept { m_hasLetters = false; }
    // Letters without a colour can be seen on this.
    void SetPaper(uint32_t color) noexcept { m_paper = color; }
    // What belongs to the page instead of a paragraph goes to the first of these.
    void PutPageFrames(std::vector<Block>& blocks);
    std::vector<Block> ReadNotes(const std::vector<int>& numbers);

    // A shape, a picture, a table or a group of them, at the place where it says that it is
    void DrawShape(PrintedPage& page, const Xml& shape, const OdfStyles& styles, int depth = 0);
    // The same somewhere else
    void DrawShapeAt(PrintedPage& page, const Xml& shape, const OdfStyles& styles, D2D1_POINT_2F corner);
    // Where it is, and how large. The width is that of what is around it.
    Frame MeasureShape(const Xml& shape, const OdfStyles& styles, float width);
    static bool IsShape(std::string_view name) noexcept;
    // How an area is filled. Nothing if nobody says it.
    std::optional<Paint> ReadFill(const OdfStyle& style, std::string_view group, const OdfStyles& styles);
    // The picture that an element means, sharp enough for this size. Null if it is not there.
    std::shared_ptr<const Picture> Load(const Xml& image, const D2D1_SIZE_F& size);

    // What stands for the number of a page, or for a text that is the same on every page
    void SetField(std::string name, std::wstring text) { m_fields.insert_or_assign(std::move(name), std::move(text)); }
    // The usual letters of everything, before any style
    static Format Beginning();

private:
    struct ListPlace // of a paragraph
    {
        const Xml* list = nullptr; // its style
        int level = 0;
        bool hasNumber = false; // Only the first paragraph has one.
    };
    static bool IsFrame(std::string_view name) noexcept;
    static bool IsGroup(std::string_view name) noexcept;

    using Numbers = std::array<int, 10>;
    struct Area // of a shape, from its corner
    {
        Outline outline;
        Frame text;
        bool isOpen = false;
    };
    class Formula;

    void ReadList(const Xml& list, const Around& around, ListPlace place, std::vector<Block>& blocks);
    void ReadParagraph(const Xml& element, const Around& around, const ListPlace& place, std::vector<Block>& blocks);
    void AddNumber(const ListPlace& place, Numbers& numbers, const Around& around, const OdfStyle& style,
                   Format& format, Paragraph& paragraph);
    void ReadInline(const Xml& element, const Format& format, const Around& around, Block& block);
    void ReadInlineItem(const Xml& item, const Format& format, const Around& around, Block& block);
    void AddText(std::wstring text, const Format& format, Block& block);
    void AddFrame(const Xml& frame, const Format& format, const Around& around, Block& block);
    void ReadTable(const Xml& table, const Around& around, std::vector<Block>& blocks);

    void DrawInside(PrintedPage& page, const Xml& shape, const OdfStyles& styles, const D2D1_SIZE_F& size, int depth);
    void DrawContent(PrintedPage& page, const Xml& frame, const OdfStyle& style, const OdfStyles& styles,
                     const Frame& whole, int depth);
    bool DrawObject(PrintedPage& page, const Xml& object, const Frame& frame);
    void DrawText(PrintedPage& page, const Xml& text, const Xml& shape, const OdfStyle& style, const OdfStyles& styles,
                  const Frame& frame, int depth);
    float MeasureText(const Xml& text, const Xml& shape, const OdfStyle& style, const OdfStyles& styles, float width);
    std::vector<Block> ReadTextOf(const Xml& text, const Xml& shape, const OdfStyle& style, const OdfStyles& styles,
                                  float width, int depth);
    static Frame ReadClip(std::string_view text, const Picture& picture);
    OdfStyle StyleOfShape(const Xml& shape, const OdfStyles& styles) const;
    Area ReadArea(const Xml& shape, const D2D1_SIZE_F& size) const;
    Pen ReadPen(const OdfStyle& style, const OdfStyles& styles, bool isFrame) const;

    static constexpr int kDeepest = 20;

    const ZipFile* m_archive;
    Typesetter& m_typesetter;
    std::map<std::string, std::wstring, std::less<>> m_fields;
    std::map<std::pair<std::string_view, int>, std::shared_ptr<const Picture>> m_pictures; // by name and size
    std::map<std::string_view, Numbers> m_lists;                                           // those that have a name
    Numbers m_numbers{};                                                                   // of the current list
    Numbers m_headings{};
    std::vector<std::pair<const Xml*, Around>> m_notes;
    std::vector<Floating> m_pageFrames;
    uint32_t m_paper = 0xffffffff;
    bool m_isFull = false;
    bool m_hasLetters = false; // on this page
    bool m_isAfterSpace = true;
};

} // namespace lc
