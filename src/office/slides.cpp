#include "pch.h"

#include "office/slides.h"
#include "office/chart.h"
#include "office/flow.h"
#include "office/shapes.h"

#include <cmath>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

const Xml& Nothing() noexcept
{
    static const Xml nothing;
    return nothing;
}

bool IsTrue(std::string_view value, bool usual = false) noexcept
{
    return value.empty() ? usual : value == "1"sv || value == "true"sv || value == "on"sv;
}

// What stands in front of a paragraph
struct Bullet
{
    enum class Kind : uint8_t
    {
        None,
        Sign,
        Number,
    };
    Kind kind = Kind::None;
    std::wstring sign;
    std::string format;
    int first = 1;
    uint32_t color = 0; // 0 if it is that of the letters
    float size = 1;
    std::wstring font;
};

// How a paragraph and its letters look
struct Look
{
    Paragraph paragraph;
    Letters letters;
    Bullet bullet;
};

// Where a shape gets what it does not say itself: from the layout of the slide, and from the master of the layout
struct Origins
{
    const Xml* layout = nullptr;
    const Xml* master = nullptr;
    std::string_view kind;
};

// How the coordinates in a group become those of the slide
struct Mapping
{
    float scaleX = 1;
    float scaleY = 1;
    float left = 0;
    float top = 0;

    Frame Apply(const Xml& place) const noexcept
    {
        const Xml& offset = place.Find("off");
        const Xml& size = place.Find("ext");
        const float x = left + scaleX * FromUnits(offset["x"]);
        const float y = top + scaleY * FromUnits(offset["y"]);
        return {x, y, x + scaleX * FromUnits(size["cx"]), y + scaleY * FromUnits(size["cy"])};
    }
};

class SlideReader
{
public:
    explicit SlideReader(const ZipFile& archive)
        : m_archive(archive), m_show(archive, FindShow(archive)), m_slide(archive, FindSlide()),
          m_layout(archive, m_slide.FileOfType("/slideLayout")), m_master(archive, m_layout.FileOfType("/slideMaster")),
          m_theme(Part(archive, m_master.FileOfType("/theme")))
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_slide.Root().IsNothing());
        m_theme.CallColors(m_master.Root().Find("clrMap"));
        for (const Part* const part : {&m_layout, &m_slide})
        {
            m_theme.CallColors(part->Root().Find("clrMapOvr").Find("overrideClrMapping"));
        }
    }

    static std::string FindShow(const ZipFile& archive)
    {
        const std::string name = Part::FindMain(archive);
        return archive.Find(name) ? name : "ppt/presentation.xml";
    }

    std::unique_ptr<PrintedPage> Read()
    {
        const Xml& size = m_show.Root().Find("sldSz");
        const Frame whole = {0, 0, std::max(FromUnits(size["cx"]), 0.0f), std::max(FromUnits(size["cy"]), 0.0f)};
        const bool isKnown = whole.right > 1 && whole.bottom > 1;
        const Frame paper = isKnown ? whole : Frame{0, 0, 720, 540};
        auto page = std::make_unique<PrintedPage>(paper.right, paper.bottom);
        DrawPaper(*page, paper);
        const bool hasMaster = IsTrue(m_slide.Root()["showMasterSp"], true);
        if (hasMaster && IsTrue(m_layout.Root()["showMasterSp"], true))
        {
            DrawShapes(*page, TreeOf(m_master), m_master, {}, false, 0);
        }
        if (hasMaster)
        {
            DrawShapes(*page, TreeOf(m_layout), m_layout, {}, false, 0);
        }
        DrawShapes(*page, TreeOf(m_slide), m_slide, {}, true, 0);
        return page;
    }

private:
    static constexpr int kDeepest = 20;

    // The first one that is not hidden
    std::string FindSlide() const
    {
        std::string first;
        for (const Xml& entry : m_show.Root().Find("sldIdLst").Items())
        {
            const std::string name = m_show.FileOf(entry);
            const ZipFile::Entry* const file = m_archive.Find(name);
            if (!file)
            {
                continue;
            }
            const std::vector<uint8_t> data = m_archive.Extract(*file);
            const std::string_view beginning(reinterpret_cast<const char*>(data.data()),
                                             std::min<size_t>(data.size(), 2000));
            if (beginning.find("show=\"0\"") == beginning.npos)
            {
                return name;
            }
            first = first.empty() ? name : first;
        }
        return first;
    }

    static const Xml& TreeOf(const Part& part) noexcept { return part.Root().Find("cSld").Find("spTree"); }

    void DrawPaper(PrintedPage& page, const Frame& paper)
    {
        for (const Part* const part : {&m_slide, &m_layout, &m_master})
        {
            const Xml& background = part->Root().Find("cSld").Find("bg");
            const Artist artist = {m_archive, *part, m_theme};
            const std::optional<Paint> own = ReadPaint(background.Find("bgPr"), artist);
            const std::optional<Paint> paint = own ? own : ReadPaintOfTheme(background.Find("bgRef"), artist);
            if (paint)
            {
                m_paper = *paint;
                m_paperFrame = paper;
                page.Fill(Outline::Around(paper), *paint, paper);
                return;
            }
        }
    }

    // --- Shapes -----------------------------------------------------------------------------------------------------

    static const Xml& PlaceholderOf(const Xml& shape) noexcept
    {
        for (const Xml& item : shape.Items())
        {
            if (item.Name().starts_with("nv"sv))
            {
                return item.Find("nvPr").Find("ph");
            }
        }
        return Nothing();
    }

    static const Xml* FindPlaceholder(const Part& part, std::string_view kind, std::string_view index) noexcept
    {
        const auto& shapes = TreeOf(part).Items();
        // The number says it, and otherwise what it is for.
        for (const bool isByNumber : {true, false})
        {
            for (const Xml& shape : shapes)
            {
                const Xml& holder = PlaceholderOf(shape);
                const std::string_view own = holder["type"];
                const bool isIt = isByNumber ? !index.empty() && holder["idx"] == index : own == kind;
                if (!holder.IsNothing() && isIt)
                {
                    return &shape;
                }
            }
        }
        return nullptr;
    }

    Origins FindOrigins(const Xml& shape, const Part& part) const
    {
        const Xml& holder = PlaceholderOf(shape);
        if (holder.IsNothing())
        {
            return {};
        }
        Origins origins{.kind = holder["type"]};
        if (&part == &m_slide)
        {
            origins.layout = FindPlaceholder(m_layout, origins.kind, holder["idx"]);
        }
        const Xml& other = origins.layout ? PlaceholderOf(*origins.layout) : holder;
        origins.kind = origins.kind.empty() ? other["type"] : origins.kind;
        // The master only has one of each, for titles and for everything else.
        const bool isTitle = origins.kind == "title"sv || origins.kind == "ctrTitle"sv;
        const bool isSmall = origins.kind == "dt"sv || origins.kind == "ftr"sv || origins.kind == "sldNum"sv;
        origins.master = FindPlaceholder(m_master, isTitle ? "title"sv : isSmall ? origins.kind : "body"sv, "");
        origins.kind = origins.kind.empty() ? "body"sv : origins.kind;
        return origins;
    }

    static const Xml& PlaceOf(const Xml& shape, const Origins& origins) noexcept
    {
        const Xml& own = shape.Find("spPr").Find("xfrm");
        const Xml& layout = origins.layout ? origins.layout->Find("spPr").Find("xfrm") : Nothing();
        return !own.IsNothing()      ? own
               : !layout.IsNothing() ? layout
               : origins.master      ? origins.master->Find("spPr").Find("xfrm")
                                     : Nothing();
    }

    void DrawShapes(PrintedPage& page, const Xml& tree, const Part& part, const Mapping& mapping, bool isSlide,
                    int depth)
    {
        for (const Xml& shape : tree.Items())
        {
            if (depth < kDeepest)
            {
                DrawShape(page, shape, part, mapping, isSlide, depth);
            }
        }
    }

    void DrawShape(PrintedPage& page, const Xml& shape, const Part& part, const Mapping& mapping, bool isSlide,
                   int depth)
    {
        const std::string_view name = shape.Name();
        const Artist artist = {m_archive, part, m_theme};
        const auto outside = page.Turned();
        if (name == "AlternateContent"sv)
        {
            const Xml& choice = shape.Find("Choice");
            DrawShapes(page, choice.Items().empty() ? shape.Find("Fallback") : choice, part, mapping, isSlide,
                       depth + 1);
        }
        else if (name == "grpSp"sv)
        {
            const Xml& place = shape.Find("grpSpPr").Find("xfrm");
            const Frame frame = mapping.Apply(place);
            const Xml& size = place.Find("chExt");
            const Xml& offset = place.Find("chOff");
            const float wide = FromUnits(size["cx"]);
            const float high = FromUnits(size["cy"]);
            Mapping inside = mapping;
            if (!place.IsNothing())
            {
                inside.scaleX = wide > 0 ? frame.Width() / wide : 1;
                inside.scaleY = high > 0 ? frame.Height() / high : 1;
                inside.left = frame.left - inside.scaleX * FromUnits(offset["x"]);
                inside.top = frame.top - inside.scaleY * FromUnits(offset["y"]);
                page.Turn(TurnAround(place, frame, outside));
            }
            DrawShapes(page, shape, part, inside, isSlide, depth + 1);
        }
        else if (name == "sp"sv || name == "cxnSp"sv || name == "pic"sv)
        {
            const Origins origins = FindOrigins(shape, part);
            const bool isHolder = !PlaceholderOf(shape).IsNothing();
            const bool isHidden = std::ranges::any_of(shape.Items(), [](const Xml& item) {
                return item.Name().starts_with("nv"sv) && IsTrue(item.Find("cNvPr")["hidden"]);
            });
            if (isHidden || (isHolder && !isSlide))
            {
                return; // The slide says what is there.
            }
            const Xml& place = PlaceOf(shape, origins);
            const Frame frame = mapping.Apply(place);
            page.Turn(TurnAround(place, frame, outside));
            if (name == "pic"sv)
            {
                DrawPicture(page, shape, artist, frame);
            }
            else
            {
                DrawFigure(page, shape, artist, origins, frame, place, outside);
            }
        }
        else if (name == "graphicFrame"sv)
        {
            DrawGraphic(page, shape, artist, mapping.Apply(shape.Find("xfrm")), depth);
        }
        page.Turn(outside);
    }

    void DrawFigure(PrintedPage& page, const Xml& shape, const Artist& artist, const Origins& origins,
                    const Frame& frame, const Xml& place, const PrintedPage::Matrix& outside)
    {
        const Xml& style = shape.Find("style");
        Shape look = ReadShape(shape.Find("spPr"), style, artist, frame);
        // What a placeholder looks like can be written in the layout.
        for (const Xml* const origin : {origins.layout, origins.master})
        {
            if (origin && look.paint.IsNothing() && look.pen.IsNothing() &&
                shape.Find("spPr").Find("noFill").IsNothing())
            {
                const Shape other = ReadShape(origin->Find("spPr"), origin->Find("style"), artist, frame);
                look.paint = other.paint;
                look.pen = other.pen;
                const bool hasOwn = !shape.Find("spPr").Find("prstGeom").IsNothing();
                look.outline = hasOwn ? look.outline : other.outline;
                look.text = hasOwn ? look.text : other.text;
            }
        }
        if (IsTrue(shape["useBgFill"]) && !m_paper.IsNothing())
        {
            page.Fill(look.outline, m_paper, m_paperFrame);
        }
        page.Fill(look.outline, look.paint, frame);
        page.Draw(std::move(look.outline), look.pen);
        // Letters are never mirrored.
        if (IsTrue(place["flipH"]) || IsTrue(place["flipV"]))
        {
            const D2D1_POINT_2F middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
            const float angle = ToNumber(place["rot"]) / 60'000 + (IsTrue(place["flipV"]) ? 180.0f : 0.0f);
            page.Turn(D2D1::Matrix3x2F::Rotation(angle, middle) * *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
        }
        DrawText(page, shape.Find("txBody"), artist, origins, look.text, ReadColor(style.Find("fontRef"), m_theme));
    }

    void DrawGraphic(PrintedPage& page, const Xml& shape, const Artist& artist, const Frame& frame, int depth)
    {
        const Xml& content = shape.Find("graphic").Find("graphicData");
        const Xml& table = content.Find("tbl");
        if (!table.IsNothing())
        {
            DrawTable(page, table, artist, frame);
        }
        DrawChart(page, content, artist, m_typesetter, frame);
        for (const Xml& item : content.Items())
        {
            if (item.Name() == "relIds"sv)
            {
                DrawDiagram(page, item, artist, frame, depth);
            }
            // Something from another program comes with a picture of it.
            const Xml& choice = item.Name() == "AlternateContent"sv ? item.Find("Choice") : content;
            const Xml& fallback = item.Name() == "AlternateContent"sv ? item.Find("Fallback") : content;
            const Xml& object =
                choice.Find("oleObj").Find("pic").IsNothing() ? fallback.Find("oleObj") : choice.Find("oleObj");
            if (!object.Find("pic").IsNothing())
            {
                DrawPicture(page, object.Find("pic"), artist, frame);
                return;
            }
        }
    }

    // Office stores what a diagram looks like, because it takes long to find that out.
    void DrawDiagram(PrintedPage& page, const Xml& about, const Artist& artist, const Frame& frame, int depth)
    {
        for (const Xml::Attribute& attribute : about.Attributes())
        {
            if (attribute.name != "dm"sv)
            {
                continue;
            }
            const Part data(m_archive, artist.part.FileOfId(attribute.value));
            constexpr std::string_view kMark = "relId=\"";
            const size_t begin = data.Text().find(kMark);
            const std::string_view rest =
                begin == std::string_view::npos ? std::string_view() : data.Text().substr(begin + kMark.size());
            const std::string own = artist.part.FileOfId(rest.substr(0, rest.find('"')));
            const Part& drawing =
                m_diagrams.emplace_back(m_archive, own.empty() ? artist.part.FileOfType("/diagramDrawing") : own);
            Mapping mapping;
            mapping.left = frame.left;
            mapping.top = frame.top;
            DrawShapes(page, drawing.Root().Find("spTree"), drawing, mapping, true, depth + 1);
        }
    }

    // --- Letters ----------------------------------------------------------------------------------------------------

    std::wstring FontOf(std::string_view name) const
    {
        const bool isEastern = name.ends_with("-ea"sv);
        return name.starts_with("+mj"sv)   ? m_theme.Font(true, isEastern)
               : name.starts_with("+mn"sv) ? m_theme.Font(false, isEastern)
                                           : FromXml(name);
    }

    void ApplyLetters(const Xml& properties, const Artist& artist, Letters& letters) const
    {
        const auto isGiven = [&](const char* name) { return !properties[name].empty(); };
        letters.size = isGiven("sz") ? std::max(ToNumber(properties["sz"]) / 100, 0.5f) : letters.size;
        letters.isBold = IsTrue(properties["b"], letters.isBold);
        letters.isItalic = IsTrue(properties["i"], letters.isItalic);
        letters.isUnderlined = isGiven("u") ? properties["u"] != "none"sv : letters.isUnderlined;
        letters.isStruck = isGiven("strike") ? properties["strike"] != "noStrike"sv : letters.isStruck;
        letters.between = isGiven("spc") ? ToNumber(properties["spc"]) / 100 : letters.between;
        if (isGiven("cap"))
        {
            letters.isCapital = properties["cap"] == "all"sv;
            letters.isSmallCapital = properties["cap"] == "small"sv;
        }
        if (isGiven("baseline"))
        {
            letters.raised = ToNumber(properties["baseline"]) / 100'000;
            letters.smaller = letters.raised != 0 ? 0.66f : 1;
        }
        const std::optional<Paint> paint = ReadPaint(properties, artist);
        if (paint)
        {
            const uint32_t color = paint->stops.empty() ? paint->color : paint->stops[0].color;
            letters.color = color >> 24 != 0 ? color : letters.color;
        }
        // Of white letters with an edge, only that can be seen on white paper.
        const std::optional<Pen> edge = ReadPen(properties.Find("ln"), artist);
        const bool isWhite = (letters.color & 0xf0f0f0) == 0xf0f0f0 || (paint && paint->IsNothing());
        letters.color = isWhite && edge && !edge->IsNothing() ? edge->color : letters.color;
        const Xml& marker = properties.Find("highlight");
        letters.marker = marker.IsNothing() ? letters.marker : ReadColor(marker, m_theme);
        const std::string_view font = properties.Find("latin")["typeface"];
        const std::string_view eastern = properties.Find("ea")["typeface"];
        letters.font = font.empty() ? letters.font : FontOf(font);
        letters.eastern = eastern.empty() ? letters.eastern : FontOf(eastern);
    }

    // Space is written in points or in shares of a line.
    static float ReadSpace(const Xml& space, float usual, float size) noexcept
    {
        const Xml& points = space.Find("spcPts");
        const Xml& share = space.Find("spcPct");
        const std::string_view value = share["val"];
        return !points.IsNothing()  ? ToNumber(points["val"]) / 100
               : !share.IsNothing() ? ToNumber(value) / (value.ends_with('%') ? 100.0f : 100'000.0f) * size * 1.2f
                                    : usual;
    }

    void ApplyParagraph(const Xml& properties, const Artist& artist, Look& look) const
    {
        if (properties.IsNothing())
        {
            return;
        }
        Paragraph& paragraph = look.paragraph;
        ApplyLetters(properties.Find("defRPr"), artist, look.letters);
        const std::string_view side = properties["algn"];
        paragraph.side = side.empty()                           ? paragraph.side
                         : side == "ctr"sv                      ? Side::Middle
                         : side == "r"sv                        ? Side::Right
                         : side == "just"sv || side == "dist"sv ? Side::Both
                                                                : Side::Left;
        paragraph.left = properties["marL"].empty() ? paragraph.left : FromUnits(properties["marL"]);
        paragraph.right = properties["marR"].empty() ? paragraph.right : FromUnits(properties["marR"]);
        paragraph.first = properties["indent"].empty() ? paragraph.first : FromUnits(properties["indent"]);
        paragraph.usualTab = properties["defTabSz"].empty() ? paragraph.usualTab : FromUnits(properties["defTabSz"]);
        paragraph.isRightToLeft = IsTrue(properties["rtl"], paragraph.isRightToLeft);
        const float size = look.letters.size;
        paragraph.before = ReadSpace(properties.Find("spcBef"), paragraph.before, size);
        paragraph.after = ReadSpace(properties.Find("spcAft"), paragraph.after, size);
        const Xml& height = properties.Find("lnSpc");
        const Xml& points = height.Find("spcPts");
        const std::string_view share = height.Find("spcPct")["val"];
        if (!points.IsNothing())
        {
            paragraph.lineHeight = {LineHeight::Kind::Exactly, ToNumber(points["val"]) / 100};
        }
        else if (!share.empty())
        {
            paragraph.lineHeight = {LineHeight::Kind::Times,
                                    ToNumber(share) / (share.ends_with('%') ? 100.0f : 100'000.0f)};
        }
        const Xml& tabs = properties.Find("tabLst");
        if (!tabs.IsNothing())
        {
            paragraph.tabs.clear();
            for (const Xml& tab : tabs.Items())
            {
                const std::string_view kind = tab["algn"];
                paragraph.tabs.push_back({.place = FromUnits(tab["pos"]),
                                          .side = kind == "ctr"sv                    ? Side::Middle
                                                  : kind == "r"sv || kind == "dec"sv ? Side::Right
                                                                                     : Side::Left});
            }
        }
        for (const Xml& item : properties.Items())
        {
            const std::string_view name = item.Name();
            Bullet& bullet = look.bullet;
            if (name == "buNone"sv)
            {
                bullet.kind = Bullet::Kind::None;
            }
            else if (name == "buChar"sv)
            {
                bullet.kind = Bullet::Kind::Sign;
                bullet.sign = FromXml(item["char"]);
            }
            else if (name == "buBlip"sv)
            {
                bullet.kind = Bullet::Kind::Sign;
                bullet.sign = L"•";
            }
            else if (name == "buAutoNum"sv)
            {
                bullet.kind = Bullet::Kind::Number;
                bullet.format = item["type"];
                bullet.first = static_cast<int>(ToNumber(item["startAt"], 1));
            }
            else if (name == "buClr"sv)
            {
                bullet.color = ReadColor(item, m_theme);
            }
            else if (name == "buSzPct"sv)
            {
                bullet.size = ToNumber(item["val"]) / (item["val"].ends_with('%') ? 100.0f : 100'000.0f);
            }
            else if (name == "buFont"sv)
            {
                bullet.font = FontOf(item["typeface"]);
            }
            else if (name == "buFontTx"sv)
            {
                bullet.font.clear();
            }
        }
    }

    static std::wstring WriteNumber(int number, std::string_view format)
    {
        std::wstring text = std::to_wstring(number);
        if (format.starts_with("alpha"sv) && number > 0)
        {
            const wchar_t first = format.starts_with("alphaUc"sv) ? L'A' : L'a';
            text = std::wstring(static_cast<size_t>(std::min((number - 1) / 26, 20)) + 1,
                                static_cast<wchar_t>(first + (number - 1) % 26));
        }
        else if (format.starts_with("roman"sv))
        {
            constexpr std::pair<int, std::wstring_view> kDigits[] = {{100, L"C"}, {90, L"XC"}, {50, L"L"},
                                                                     {40, L"XL"}, {10, L"X"},  {9, L"IX"},
                                                                     {5, L"V"},   {4, L"IV"},  {1, L"I"}};
            text.clear();
            for (const auto& [value, digits] : kDigits)
            {
                for (; number >= value && text.size() < 50; number -= value)
                {
                    text += digits;
                }
            }
            if (format.starts_with("romanLc"sv))
            {
                CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
            }
        }
        return format.ends_with("ParenBoth"sv) ? L"(" + text + L")"
               : format.ends_with("ParenR"sv)  ? text + L")"
               : format.ends_with("Plain"sv)   ? text
               : format.ends_with("Minus"sv)   ? text + L"-"
                                               : text + L".";
    }

    static const Xml& LevelOf(const Xml& list, int level)
    {
        const std::string name = "lvl" + std::to_string(level + 1) + "pPr";
        return list.Find(name);
    }

    // The paragraphs of a text. The lists say how each level looks, and the last one counts most.
    std::vector<Block> ReadText(const Xml& body, const Artist& artist, const std::vector<const Xml*>& lists,
                                uint32_t color, float scale, float lineScale, bool isBold = false)
    {
        std::vector<Block> blocks;
        std::array<int, 9> numbers{};
        for (const Xml& element : body.Items())
        {
            if (element.Name() != "p"sv)
            {
                continue;
            }
            const Xml& properties = element.Find("pPr");
            const auto level = static_cast<size_t>(std::clamp(ToNumber(properties["lvl"]), 0.0f, 8.0f));
            Look look;
            look.letters.font = m_theme.Font(false);
            look.letters.eastern = m_theme.Font(false, true);
            look.letters.size = 18;
            look.letters.color = m_theme.ColorOf("tx1");
            for (const Xml* const list : lists)
            {
                ApplyParagraph(LevelOf(*list, static_cast<int>(level)), artist, look);
            }
            look.letters.color = color != 0 ? color : look.letters.color;
            look.letters.isBold = look.letters.isBold || isBold;
            ApplyParagraph(properties, artist, look);

            Paragraph& paragraph = look.paragraph;
            const auto addPiece = [&](std::wstring text, const Xml& own) {
                Letters letters = look.letters;
                ApplyLetters(own, artist, letters);
                letters.size *= scale;
                paragraph.pieces.push_back({.text = std::move(text), .letters = std::move(letters)});
            };
            for (const Xml& item : element.Items())
            {
                if (item.Name() == "r"sv || item.Name() == "fld"sv)
                {
                    std::wstring text = FromXml(item.Find("t").WholeText());
                    std::ranges::replace(text, L'\v', L'\n');
                    addPiece(std::move(text), item.Find("rPr"));
                }
                else if (item.Name() == "br"sv)
                {
                    addPiece(L"\n", item.Find("rPr"));
                }
                else if (item.Name() == "AlternateContent"sv || item.Name() == "m"sv)
                {
                    std::wstring formula;
                    CollectText(item.Name() == "m"sv ? item : item.Find("Choice"), formula, 0);
                    addPiece(std::move(formula), Nothing());
                }
            }
            paragraph.end = paragraph.pieces.empty() ? look.letters : paragraph.pieces.back().letters;
            if (paragraph.pieces.empty())
            {
                ApplyLetters(element.Find("endParaRPr"), artist, paragraph.end);
                paragraph.end.size *= scale;
            }
            AddBullet(look, numbers[level], scale);
            std::fill(numbers.begin() + static_cast<ptrdiff_t>(level) + 1, numbers.end(), 0);
            paragraph.before = blocks.empty() ? 0 : paragraph.before * scale;
            paragraph.after *= scale;
            paragraph.lineHeight.value *= paragraph.lineHeight.kind == LineHeight::Kind::Times ? lineScale : scale;
            blocks.push_back({.paragraph = std::move(paragraph)});
        }
        return blocks;
    }

    static void CollectText(const Xml& parent, std::wstring& text, int depth)
    {
        for (const Xml& item : parent.Items())
        {
            text += item.Name() == "t"sv ? FromXml(item.WholeText()) : L"";
            if (depth < kDeepest)
            {
                CollectText(item, text, depth + 1);
            }
        }
    }

    void AddBullet(Look& look, int& number, float scale) const
    {
        Paragraph& paragraph = look.paragraph;
        const Bullet& bullet = look.bullet;
        const bool isEmpty =
            std::ranges::all_of(paragraph.pieces, [](const Piece& piece) { return piece.text.empty(); });
        if (bullet.kind != Bullet::Kind::Number)
        {
            number = 0;
        }
        if (bullet.kind == Bullet::Kind::None || isEmpty)
        {
            return;
        }
        Letters letters = paragraph.pieces[0].letters;
        letters.isUnderlined = false;
        letters.color = bullet.color != 0 ? bullet.color : letters.color;
        letters.size = look.letters.size * scale * bullet.size;
        letters.font = bullet.font.empty() ? letters.font : bullet.font;
        std::wstring text = bullet.sign;
        if (bullet.kind == Bullet::Kind::Number)
        {
            text = WriteNumber(bullet.first + number++, bullet.format);
        }
        paragraph.pieces.insert(paragraph.pieces.begin(),
                                {.text = text + (paragraph.first < 0 ? L"\t" : L""), .letters = letters});
    }

    void DrawText(PrintedPage& page, const Xml& body, const Artist& artist, const Origins& origins, const Frame& frame,
                  uint32_t color)
    {
        if (body.IsNothing())
        {
            return;
        }
        // The closest one counts most.
        const std::array<const Xml*, 3> bodies = {&body, origins.layout ? &origins.layout->Find("txBody") : &Nothing(),
                                                  origins.master ? &origins.master->Find("txBody") : &Nothing()};
        const auto valueOf = [&](const char* name) {
            for (const Xml* const each : bodies)
            {
                const std::string_view value = each->Find("bodyPr")[name];
                if (!value.empty())
                {
                    return value;
                }
            }
            return std::string_view();
        };
        const auto inset = [&](const char* name, float usual) {
            const std::string_view value = valueOf(name);
            return value.empty() ? usual : FromUnits(value);
        };

        const Xml& styles = m_master.Root().Find("txStyles");
        const bool isTitle = origins.kind == "title"sv || origins.kind == "ctrTitle"sv;
        const bool isOther =
            origins.kind.empty() || origins.kind == "dt"sv || origins.kind == "ftr"sv || origins.kind == "sldNum"sv;
        std::vector<const Xml*> lists;
        if (isOther)
        {
            lists.push_back(&m_show.Root().Find("defaultTextStyle"));
        }
        lists.push_back(&styles.Find(isTitle ? "titleStyle" : isOther ? "otherStyle" : "bodyStyle"));
        for (size_t i = bodies.size(); i > 0; --i)
        {
            lists.push_back(&bodies[i - 1]->Find("lstStyle"));
        }
        const Xml& fit = body.Find("bodyPr").Find("normAutofit");
        const auto shareOf = [](std::string_view value, float usual) {
            return value.empty() ? usual : ToNumber(value) / (value.ends_with('%') ? 100.0f : 100'000.0f);
        };
        const float scale = std::clamp(shareOf(fit["fontScale"], 1), 0.1f, 1.0f);
        const float lineScale = 1 - std::clamp(shareOf(fit["lnSpcReduction"], 0), 0.0f, 0.5f);
        std::vector<Block> blocks = ReadText(body, artist, lists, color, scale, lineScale);

        const std::string_view direction = valueOf("vert");
        const bool isUp = direction == "vert270"sv;
        const bool isDown = direction == "vert"sv || direction == "eaVert"sv;
        Frame inside = {frame.left + inset("lIns", 7.2f), frame.top + inset("tIns", 3.6f),
                        frame.right - inset("rIns", 7.2f), frame.bottom - inset("bIns", 3.6f)};
        const auto outside = page.Turned();
        if (isUp || isDown)
        {
            const D2D1_POINT_2F middle = {(inside.left + inside.right) / 2, (inside.top + inside.bottom) / 2};
            const float width = inside.Height() / 2;
            const float height = inside.Width() / 2;
            inside = {middle.x - width, middle.y - height, middle.x + width, middle.y + height};
            page.Turn(D2D1::Matrix3x2F::Rotation(isUp ? -90.0f : 90.0f, middle) *
                      *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
        }
        const bool isWrapped = valueOf("wrap") != "none"sv && inside.Width() > 1;
        for (Block& block : blocks)
        {
            block.paragraph->isWrapped = isWrapped;
        }
        Flow flow(m_typesetter, std::max(inside.Width(), 1.0f));
        flow.Put(blocks);
        const std::string_view anchor = valueOf("anchor");
        const float unused = inside.Height() - flow.Bottom();
        flow.Draw(page, inside.left, inside.top + (anchor == "ctr"sv ? unused / 2 : anchor == "b"sv ? unused : 0));
        page.Turn(outside);
    }

    // --- Tables -----------------------------------------------------------------------------------------------------

    // What the style of a table says about a cell
    struct CellLook
    {
        std::optional<Paint> paint;
        Sides<std::optional<Pen>> edges;
        uint32_t color = 0;
        bool isBold = false;
    };

    const Xml& FindTableStyle(std::string_view id)
    {
        if (m_tableStyles.Name().empty())
        {
            m_tableStyles = Part(m_archive, m_show.FileOfType("/tableStyles"));
        }
        for (const Xml& style : m_tableStyles.Root().Items())
        {
            if (style["styleId"] == id)
            {
                return style;
            }
        }
        return Nothing();
    }

    void ApplyStyle(const Xml& part, const Artist& artist, const Sides<bool>& isAtEdge, CellLook& look) const
    {
        const Xml& letters = part.Find("tcTxStyle");
        look.isBold = letters["b"].empty() ? look.isBold : letters["b"] == "on"sv;
        const uint32_t color = ReadColor(letters, m_theme);
        look.color = color != 0 ? color : look.color;
        const Xml& cell = part.Find("tcStyle");
        const std::optional<Paint> paint = ReadPaint(cell.Find("fill"), artist);
        look.paint = paint ? paint : look.paint;
        constexpr const char* kSides[] = {"left", "top", "right", "bottom"};
        for (size_t side = 0; side < 4; ++side)
        {
            const Xml& edges = cell.Find("tcBdr");
            const Xml& edge = edges.Find(isAtEdge[side] ? kSides[side] : side % 2 == 0 ? "insideV" : "insideH");
            const std::optional<Pen> pen = ReadPen(edge.Find("ln"), artist);
            look.edges[side] = pen ? pen : look.edges[side];
        }
    }

    // The most common styles are only known by a number.
    CellLook UsualLook(std::string_view id, bool isTitle, bool isBand) const
    {
        constexpr std::pair<std::string_view, const char*> kStyles[] = {
            {"{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}", "accent1"},
            {"{21E4AEA4-8DFA-4A89-87EB-49C32662AFE0}", "accent2"},
            {"{F5AB1C69-6EDB-4FF4-983F-18BD219EF322}", "accent3"},
            {"{00A15C55-8517-42AA-B614-E9B94910E393}", "accent4"},
            {"{7DF18680-E054-41AD-8BC1-D1AEF772440D}", "accent5"},
            {"{93296810-A885-4BE3-A3E7-6D5BEEA58F35}", "accent6"},
            {"{073A0DAA-6AF3-43AB-8588-CEC1D06C72B9}", "dk1"},
        };
        const auto found = std::ranges::find(kStyles, id, &std::pair<std::string_view, const char*>::first);
        CellLook look;
        if (found == std::end(kStyles))
        {
            return look;
        }
        const uint32_t color = m_theme.ColorOf(found->second);
        const float share = isTitle ? 1.0f : isBand ? 0.4f : 0.2f;
        uint32_t paper = 0xff000000;
        for (const int shift : {0, 8, 16})
        {
            const auto channel = static_cast<float>(color >> shift & 255);
            paper |= static_cast<uint32_t>(channel * share + 255 * (1 - share)) << shift;
        }
        look.paint = Paint{.color = paper};
        look.color = isTitle ? m_theme.ColorOf("bg1") : 0;
        look.isBold = isTitle;
        look.edges.fill(Pen{0xffffffff, 1});
        return look;
    }

    void DrawTable(PrintedPage& page, const Xml& element, const Artist& artist, const Frame& frame)
    {
        const Xml& properties = element.Find("tblPr");
        const std::string_view id = properties.Find("tableStyleId").Text();
        const Xml& style = FindTableStyle(id);
        Table table;
        for (const Xml& column : element.Find("tblGrid").Items())
        {
            table.columns.push_back(FromUnits(column["w"]));
        }
        std::vector<const Xml*> rows;
        for (const Xml& row : element.Items())
        {
            if (row.Name() == "tr"sv)
            {
                rows.push_back(&row);
            }
        }
        const bool hasFirstRow = IsTrue(properties["firstRow"]);
        const bool hasLastRow = IsTrue(properties["lastRow"]);
        const bool hasBands = IsTrue(properties["bandRow"]);
        const Artist themed = {m_archive, artist.part, m_theme};
        std::vector<std::vector<std::optional<Paint>>> paints;
        for (size_t row = 0; row < rows.size(); ++row)
        {
            Row made{.height = FromUnits((*rows[row])["h"])};
            size_t column = 0;
            for (const Xml& cell : rows[row]->Items())
            {
                if (cell.Name() != "tc"sv || IsTrue(cell["hMerge"]))
                {
                    continue;
                }
                const auto span = static_cast<size_t>(std::clamp(ToNumber(cell["gridSpan"], 1), 1.0f, 100.0f));
                const bool isTitle = hasFirstRow && row == 0;
                const bool isBand = hasBands && (row - (hasFirstRow ? 1 : 0)) % 2 == 0 && !isTitle;
                const Sides<bool> isAtEdge = {column == 0, row == 0, column + span >= table.columns.size(),
                                              row + 1 == rows.size()};
                CellLook look = style.IsNothing() ? UsualLook(id, isTitle, isBand) : CellLook();
                ApplyStyle(style.Find("wholeTbl"), themed, isAtEdge, look);
                if (isBand)
                {
                    ApplyStyle(style.Find("band1H"), themed, isAtEdge, look);
                }
                if (IsTrue(properties["firstCol"]) && column == 0)
                {
                    ApplyStyle(style.Find("firstCol"), themed, isAtEdge, look);
                }
                if (hasLastRow && row + 1 == rows.size())
                {
                    ApplyStyle(style.Find("lastRow"), themed, isAtEdge, look);
                }
                if (isTitle)
                {
                    ApplyStyle(style.Find("firstRow"), themed,
                               {column == 0, true, column + span >= table.columns.size(), true}, look);
                }

                const Xml& own = cell.Find("tcPr");
                const std::optional<Paint> paint = ReadPaint(own, artist);
                constexpr const char* kLines[] = {"lnL", "lnT", "lnR", "lnB"};
                Cell result{.columns = static_cast<int>(span), .isContinued = IsTrue(cell["vMerge"])};
                const Paint paper = paint ? *paint : look.paint.value_or(Paint());
                result.paper = paper.stops.empty() ? paper.color : paper.stops[0].color;
                for (size_t side = 0; side < 4; ++side)
                {
                    const std::optional<Pen> pen = ReadPen(own.Find(kLines[side]), artist);
                    result.edges[side] = pen ? *pen : look.edges[side].value_or(Pen());
                }
                const auto margin = [&](const char* name, float usual) {
                    return own[name].empty() ? usual : FromUnits(own[name]);
                };
                result.margins = {margin("marL", 7.2f), margin("marT", 3.6f), margin("marR", 7.2f),
                                  margin("marB", 3.6f)};
                const std::string_view anchor = own["anchor"];
                result.side = anchor == "ctr"sv ? Side::Middle : anchor == "b"sv ? Side::Right : Side::Left;
                const Xml& body = cell.Find("txBody");
                const std::vector<const Xml*> lists = {&m_show.Root().Find("defaultTextStyle"),
                                                       &m_master.Root().Find("txStyles").Find("otherStyle"),
                                                       &body.Find("lstStyle")};
                result.blocks = ReadText(body, artist, lists, look.color, 1, 1, look.isBold);
                made.cells.push_back(std::move(result));
                column += span;
            }
            table.rows.push_back(std::move(made));
        }
        std::vector<Block> blocks(1);
        blocks[0].table = std::make_unique<Table>(std::move(table));
        Flow flow(m_typesetter, std::max(frame.Width(), 1.0f));
        flow.Put(blocks);
        flow.Draw(page, frame.left, frame.top);
    }

    const ZipFile& m_archive;
    Part m_show;
    Part m_slide;
    Part m_layout;
    Part m_master;
    Part m_tableStyles{m_archive, ""};
    std::deque<Part> m_diagrams;
    Paint m_paper; // of the slide
    Frame m_paperFrame;
    Theme m_theme;
    Typesetter m_typesetter;
};

} // namespace

bool IsPresentation(const ZipFile& archive) noexcept
{
    try
    {
        const std::string name = SlideReader::FindShow(archive);
        return archive.Find(name) && name.find("presentation") != std::string::npos && name.ends_with(".xml");
    }
    CATCH_LOG();
    return false;
}

std::unique_ptr<PictureReader> OpenPresentation(const ZipFile& archive)
{
    return SlideReader(archive).Read();
}

} // namespace lc
