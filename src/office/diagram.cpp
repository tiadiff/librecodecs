#include "pch.h"

#include "office/diagram.h"
#include "office/flow.h"
#include "office/format.h"
#include "office/package.h"
#include "office/shapes.h"

#include <cmath>
#include <list>
#include <numbers>
#include <ranges>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

using Point = D2D1_POINT_2F;

constexpr float kInch = 72;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr const char* kDocument = "visio/document.xml";
constexpr std::string_view kThemed = "Themed"; // Then the theme of the document says it.
constexpr int kDeepest = 30;
constexpr uint32_t kPaper = 0xffffffff;

// All cells and sections of something, which are elements called Cell and Section
const Xml& FindNamed(const Xml& parent, std::string_view kind, std::string_view name) noexcept
{
    static const Xml kNothing;
    const auto found =
        std::ranges::find_if(parent.Items(), [&](const Xml& item) { return item.Name() == kind && item["N"] == name; });
    return found != parent.Items().end() ? *found : kNothing;
}

std::string_view ValueOf(const Xml& parent, std::string_view name) noexcept
{
    return FindNamed(parent, "Cell"sv, name)["V"];
}

// From 0 to 1
float LightnessOf(uint32_t color) noexcept
{
    const auto [least, most] = std::minmax({color >> 16 & 255, color >> 8 & 255, color & 255});
    return static_cast<float>(least + most) / 510;
}

int ToInteger(std::string_view text, int usual = 0) noexcept
{
    return static_cast<int>(ToNumber(text, static_cast<float>(usual)));
}

// Such as "NURBS(1,3,0,0,0.5,0,0,1)": all numbers in it
std::vector<float> ReadNumbers(std::string_view text)
{
    std::vector<float> numbers;
    text.remove_prefix(std::min(text.find('(') + 1, text.size())); // 0 if there is none
    while (!text.empty())
    {
        const std::string_view number = text.substr(0, text.find_first_of(",)"));
        const size_t begin = std::min(number.find_first_not_of(" \t\r\n"), number.size());
        numbers.push_back(ToNumber(number.substr(begin)));
        text.remove_prefix(std::min(number.size() + 1, text.size()));
    }
    return numbers;
}

// --- Curves ---------------------------------------------------------------------------------------------------------

// A line through many points of a curve looks the same.
constexpr int kPoints = 48;

// The part of a circle that goes from one point through another one to a third one
void AddCircle(std::vector<Point>& points, Point first, Point through, Point last)
{
    const float ax = through.x - first.x;
    const float ay = through.y - first.y;
    const float bx = last.x - first.x;
    const float by = last.y - first.y;
    const float twice = 2 * (ax * by - ay * bx);
    if (std::abs(twice) < 1e-9f)
    {
        points.push_back(last);
        return;
    }
    const float a = ax * ax + ay * ay;
    const float b = bx * bx + by * by;
    const Point middle = {first.x + (by * a - ay * b) / twice, first.y + (ax * b - bx * a) / twice};
    const float radius = std::hypot(first.x - middle.x, first.y - middle.y);
    const float begin = std::atan2(first.y - middle.y, first.x - middle.x);
    const auto turnTo = [&](Point point) {
        const float turn = std::atan2(point.y - middle.y, point.x - middle.x) - begin;
        return turn < 0 ? turn + 2 * kPi : turn;
    };
    const float end = turnTo(last);
    const float sweep = turnTo(through) < end ? end : end - 2 * kPi;
    for (int i = 1; i < kPoints; ++i)
    {
        const float angle = begin + sweep * static_cast<float>(i) / kPoints;
        points.push_back({middle.x + radius * std::cos(angle), middle.y + radius * std::sin(angle)});
    }
    points.push_back(last);
}

// The same for an ellipse, whose longer axis has this angle. Without that, it would be a circle.
void AddEllipticalArc(std::vector<Point>& points, Point first, Point through, Point last, float angle, float share)
{
    const float cosine = std::cos(angle);
    const float sine = std::sin(angle);
    const float stretch = std::isfinite(share) && std::abs(share) > 1e-6f ? share : 1;
    const auto toCircle = [&](Point point) {
        return Point{(point.x * cosine + point.y * sine) / stretch, point.y * cosine - point.x * sine};
    };
    std::vector<Point> circle;
    AddCircle(circle, toCircle(first), toCircle(through), toCircle(last));
    for (const Point& point : circle)
    {
        const float along = point.x * stretch;
        points.push_back({along * cosine - point.y * sine, along * sine + point.y * cosine});
    }
}

struct WeightedPoint
{
    Point place;
    float knot = 0;
    float weight = 1;
};

// A curve that is attracted by some points
void AddSpline(std::vector<Point>& points, const std::vector<WeightedPoint>& attractors, std::vector<float> knots,
               int degree)
{
    const auto count = static_cast<int>(attractors.size());
    degree = std::clamp(degree, 1, std::max(count - 1, 1));
    if (count < 2)
    {
        return;
    }
    while (static_cast<int>(knots.size()) < count + degree + 1)
    {
        knots.push_back(knots.empty() ? 0 : knots.back());
    }
    std::ranges::sort(knots);
    const float begin = knots[static_cast<size_t>(degree)];
    const float end = knots[static_cast<size_t>(count)];
    const int steps = std::min(kPoints * std::max(count / 4, 1), 1000);
    for (int step = 1; step <= steps && end > begin; ++step)
    {
        const float at = begin + (end - begin) * static_cast<float>(step) / static_cast<float>(steps);
        int span = degree;
        while (span + 1 < count && knots[static_cast<size_t>(span) + 1] <= at)
        {
            ++span;
        }
        // Between two of them there is always another one, until only one is left.
        struct Mixed
        {
            float x;
            float y;
            float weight;
        };
        std::vector<Mixed> mixed;
        for (int i = span - degree; i <= span; ++i)
        {
            const WeightedPoint& point = attractors[static_cast<size_t>(i)];
            mixed.push_back({point.place.x * point.weight, point.place.y * point.weight, point.weight});
        }
        for (int level = 1; level <= degree; ++level)
        {
            for (int i = degree; i >= level; --i)
            {
                const float low = knots[static_cast<size_t>(span - degree + i)];
                const float high = knots[static_cast<size_t>(span + 1 + i - level)];
                const float share = high > low ? (at - low) / (high - low) : 0;
                Mixed& one = mixed[static_cast<size_t>(i)];
                const Mixed& other = mixed[static_cast<size_t>(i) - 1];
                one = {other.x + (one.x - other.x) * share, other.y + (one.y - other.y) * share,
                       other.weight + (one.weight - other.weight) * share};
            }
        }
        const Mixed& result = mixed.back();
        const float weight = std::abs(result.weight) > 1e-9f ? result.weight : 1;
        points.push_back({result.x / weight, result.y / weight});
    }
    points.push_back(attractors.back().place);
}

// Lines that meet in a corner go around it. Curves stay as they are.
Outline MakeRound(const Outline& outline, float radius)
{
    Outline round;
    std::vector<Point> corners; // of the lines that belong together
    const auto finish = [&](bool isClosed) {
        constexpr float kNearly = 1e-3f;
        const auto distance = [](Point from, Point to) { return std::hypot(to.x - from.x, to.y - from.y); };
        if (isClosed && corners.size() > 2 && distance(corners.front(), corners.back()) < kNearly)
        {
            corners.pop_back();
        }
        const size_t count = corners.size();
        for (size_t i = 0; i < count; ++i)
        {
            const Point here = corners[i];
            const Point before = corners[(i + count - 1) % count];
            const Point after = corners[(i + 1) % count];
            const float in = distance(before, here);
            const float out = distance(here, after);
            const bool isEnd = count < 3 || (!isClosed && (i == 0 || i + 1 == count)) || in < kNearly || out < kNearly;
            // Half the angle between both lines says how far away from the corner the curve begins.
            const float cosine =
                isEnd ? 1
                      : ((before.x - here.x) * (after.x - here.x) + (before.y - here.y) * (after.y - here.y)) /
                            (in * out);
            const float half = std::acos(std::clamp(cosine, -1.0f, 1.0f)) / 2;
            const float length = isEnd ? 0 : std::min({radius / std::max(std::tan(half), 1e-3f), in / 2, out / 2});
            if (length < kNearly)
            {
                i == 0 ? round.MoveTo(here.x, here.y) : round.LineTo(here.x, here.y);
                continue;
            }
            const float turn = kPi / 2 - half;
            const float share = 1 - 4.0f / 3 * std::tan(turn / 2) / std::tan(turn);
            const auto towards = [&](Point to, float whole, float part) {
                return Point{here.x + (to.x - here.x) * length * part / whole,
                             here.y + (to.y - here.y) * length * part / whole};
            };
            const Point begin = towards(before, in, 1);
            i == 0 ? round.MoveTo(begin.x, begin.y) : round.LineTo(begin.x, begin.y);
            round.CurveTo(towards(before, in, share), towards(after, out, share), towards(after, out, 1));
        }
        if (isClosed && count > 0)
        {
            round.Close();
        }
        corners.clear();
    };
    const Point* next = outline.places.data();
    for (size_t i = 0; i < outline.steps.size(); ++i)
    {
        switch (outline.steps[i])
        {
        case Outline::Step::Move:
        case Outline::Step::Trace:
            finish(false);
            corners.push_back(*next++);
            break;
        case Outline::Step::Line:
            corners.push_back(*next++);
            break;
        case Outline::Step::Curve:
            return outline;
        case Outline::Step::Close:
            finish(true);
            break;
        }
    }
    finish(false);
    return round;
}

// --- The document ---------------------------------------------------------------------------------------------------

class DiagramReader
{
public:
    explicit DiagramReader(const ZipFile& archive)
        : m_archive(archive), m_document(archive, kDocument), m_pages(archive, m_document.FileOfType("/pages")),
          m_masters(archive, m_document.FileOfType("/masters"))
    {
        for (const std::string& name : m_document.FilesOfType("/theme"))
        {
            try
            {
                Theme theme(Part(archive, name));
                const Xml& colors = theme.Where().Root().Find("themeElements").Find("clrScheme");
                const int number = ToInteger(FindExtension(colors, "schemeID")["schemeEnum"]);
                m_themes.push_back({std::move(theme), number});
            }
            CATCH_LOG(); // Without it, only some colours are different.
        }
    }

    std::unique_ptr<PrintedPage> Read()
    {
        const auto& pages = m_pages.Root().Items();
        const auto first = std::ranges::find_if(
            pages, [](const Xml& page) { return page.Name() == "Page"sv && page["Background"] != "1"sv; });
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, first == pages.end());
        const Xml& sheet = first->Find("PageSheet");
        const float paper = ToNumber(ValueOf(sheet, "PageScale"), 1);
        const float drawn = ToNumber(ValueOf(sheet, "DrawingScale"), 1);
        m_scale = kInch * (paper > 0 && drawn > 0 ? paper / drawn : 1);
        const float width = ToNumber(ValueOf(sheet, "PageWidth"), 8.5f) * m_scale;
        const float height = ToNumber(ValueOf(sheet, "PageHeight"), 11) * m_scale;
        auto page = std::make_unique<PrintedPage>(width, height);
        page->Turn(D2D1::Matrix3x2F::Translation(0, height)); // It begins below.

        // What is the same on several pages is on another one behind them.
        std::vector<const Xml*> behind = {&*first};
        while (behind.size() < kMostPages)
        {
            const std::string_view name = behind.back()->operator[]("BackPage");
            const auto next =
                std::ranges::find_if(pages, [&](const Xml& each) { return !name.empty() && each["ID"] == name; });
            if (next == pages.end())
            {
                break;
            }
            behind.push_back(&*next);
        }
        for (const Xml* const each : behind | std::views::reverse)
        {
            m_sheet = &each->Find("PageSheet");
            const Part& part = m_parts.emplace_back(m_archive, m_pages.FileOf(each->Find("Rel")), kMostElements);
            for (const Xml& shape : part.Root().Find("Shapes").Items())
            {
                Draw(*page, {&shape, nullptr, nullptr, &part}, 0);
            }
        }
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, page->IsEmpty());
        CropToShapes(*page, width, height);
        return page;
    }

private:
    static constexpr size_t kMostPages = 5;
    static constexpr size_t kMostElements = 1'000'000;

    // Something on the page. What it does not say itself is written in its master, and after that in a style.
    struct Figure
    {
        const Xml* own = nullptr;
        const Xml* master = nullptr;
        const Xml* masterRoot = nullptr; // in which the masters of its parts are
        const Part* part = nullptr;      // to which its pictures belong
        const Part* masterPart = nullptr;
    };
    enum class Style : uint8_t
    {
        None,
        Line,
        Fill,
        Text,
    };

    // Shapes on a large page could be too small, and some are beside it. The small pictures by Visio do the same.
    static void CropToShapes(PrintedPage& page, float width, float height)
    {
        constexpr float kLeast = 36;
        constexpr float kMost = 3;
        const Frame used = *page.Used();
        const float longer = std::max({used.Width(), used.Height(), kLeast});
        if (longer < kMost * std::max(width, height)) // otherwise, something is very far away
        {
            const float margin = longer / 30;
            const float x = std::max((kLeast - used.Width()) / 2, 0.0f) + margin;
            const float y = std::max((kLeast - used.Height()) / 2, 0.0f) + margin;
            page.CropTo({used.left - x, used.top - y, used.right + x, used.bottom + y});
        }
    }

    // --- Values -----------------------------------------------------------------------------------------------------

    std::string_view Value(const Figure& figure, std::string_view name, Style style = Style::None) const
    {
        std::string_view value;
        for (const Xml* const each : {figure.own, figure.master})
        {
            value = each && value.empty() ? ValueOf(*each, name) : value;
        }
        value = value.empty() && style != Style::None ? ValueOf(*FindStyle(figure, style, name), name) : value;
        return value == kThemed && !ThemeOf(figure) ? ValueOf(FirstStyle(), name) : value;
    }

    // The one on which all others are based
    const Xml& FirstStyle() const noexcept
    {
        static const Xml kNothing;
        const std::vector<Xml>& styles = m_document.Root().Find("StyleSheets").Items();
        return styles.empty() ? kNothing : styles[0];
    }

    float Number(const Figure& figure, std::string_view name, float usual = 0, Style style = Style::None) const
    {
        return ToNumber(Value(figure, name, style), usual);
    }

    // The style in which there is something with this name. Every one of them can be based on another one.
    const Xml* FindStyle(const Figure& figure, Style style, std::string_view name) const
    {
        static const Xml kNothing;
        const std::string_view kind = style == Style::Line   ? "LineStyle"sv
                                      : style == Style::Fill ? "FillStyle"sv
                                                             : "TextStyle"sv;
        std::string_view number;
        for (const Xml* const each : {figure.own, figure.master})
        {
            number = each && number.empty() ? (*each)[kind] : number;
        }
        const Xml& styles = m_document.Root().Find("StyleSheets");
        for (int depth = 0; depth < kDeepest && !number.empty(); ++depth)
        {
            const auto sheet =
                std::ranges::find_if(styles.Items(), [&](const Xml& each) { return each["ID"] == number; });
            if (sheet == styles.Items().end())
            {
                break;
            }
            const bool isHere = !ValueOf(*sheet, name).empty() || !FindNamed(*sheet, "Section"sv, name).IsNothing();
            if (isHere)
            {
                return &*sheet;
            }
            number = (*sheet)[kind];
        }
        return &kNothing;
    }

    // Something in one of the rows of a section, such as the size of some letters
    std::string_view RowValue(const Figure& figure, std::string_view section, int row, std::string_view name,
                              Style style = Style::Text) const
    {
        const auto find = [&](const Xml& parent, int number) {
            for (const Xml& item : FindNamed(parent, "Section"sv, section).Items())
            {
                if (ToInteger(item["IX"]) == number)
                {
                    return ValueOf(item, name);
                }
            }
            return std::string_view();
        };
        std::string_view value;
        for (const Xml* const each : {figure.own, figure.master})
        {
            value = each && value.empty() ? find(*each, row) : value;
        }
        value = value.empty() ? find(*FindStyle(figure, style, section), 0) : value;
        return value == kThemed && !ThemeOf(figure) ? find(FirstStyle(), 0) : value;
    }

    // Written as a number of the list for the whole document, or like #rrggbb. 0 if it is something else.
    uint32_t ToColorOf(std::string_view value) const
    {
        constexpr std::array<uint32_t, 24> kColors = {
            0x000000, 0xffffff, 0xff0000, 0x00ff00, 0x0000ff, 0xffff00, 0xff00ff, 0x00ffff,
            0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080, 0xc0c0c0, 0xe6e6e6,
            0xcdcdcd, 0xb3b3b3, 0x9a9a9a, 0x808080, 0x666666, 0x4d4d4d, 0x333333, 0x1a1a1a,
        };
        if (value.starts_with('#'))
        {
            return ToColor(value);
        }
        if (value.empty() || value == kThemed)
        {
            return 0;
        }
        for (const Xml& color : m_document.Root().Find("Colors").Items())
        {
            if (color["IX"] == value)
            {
                return ToColor(color["RGB"]);
            }
        }
        const auto number = static_cast<size_t>(std::max(ToInteger(value), 0));
        return 0xff000000 | (number < kColors.size() ? kColors[number] : 0);
    }

    // The colour behind letters. Numbers are larger by one, because 0 means that there is none, and so does 255.
    uint32_t ToMarker(std::string_view value) const
    {
        const int number = ToInteger(value);
        return value.starts_with('#')       ? ToColor(value)
               : number > 0 && number < 255 ? ToColorOf(std::to_string(number - 1))
                                            : 0;
    }

    static uint32_t WithTransparency(uint32_t color, float share) noexcept
    {
        const float opacity = 1 - std::clamp(share, 0.0f, 1.0f);
        return color == 0 ? 0 : (color & 0xffffff) | static_cast<uint32_t>(std::lround(255 * opacity)) << 24;
    }

    // --- Themes -----------------------------------------------------------------------------------------------------

    struct NumberedTheme
    {
        Theme theme;
        int number = 0;
    };
    // An entry in one of the lists of a theme, and the colour that it gets
    struct ThemedStyle
    {
        const Theme& theme;
        const Xml& style;
        uint32_t color = 0;
    };

    // What only Visio knows is in extensions.
    static const Xml& FindExtension(const Xml& parent, std::string_view name) noexcept
    {
        static const Xml kNothing;
        for (const Xml& extension : parent.Find("extLst").Items())
        {
            if (const Xml& found = extension.Find(name); !found.IsNothing())
            {
                return found;
            }
        }
        return kNothing;
    }

    static const Xml& ItemOf(const Xml& list, int number) noexcept
    {
        static const Xml kNothing;
        const auto count = static_cast<int>(list.Items().size());
        return count > 0 ? list.Items()[static_cast<size_t>(std::clamp(number, 0, count - 1))] : kNothing;
    }

    // Null if the shape has none.
    const Theme* ThemeOf(const Figure& figure) const
    {
        constexpr int kSameAsPage = 65534;
        const int own = ToInteger(Value(figure, "ColorSchemeIndex"), kSameAsPage);
        const int number = own >= kSameAsPage ? ToInteger(ValueOf(*m_sheet, "ColorSchemeIndex")) : own;
        if (number == 0 || m_themes.empty())
        {
            return nullptr;
        }
        const auto found = std::ranges::find(m_themes, number, &NumberedTheme::number);
        return found != m_themes.end() ? &found->theme : &m_themes[0].theme;
    }

    // Some shapes want another colour if theirs is too similar to what is behind it.
    uint32_t MakeVisible(const Figure& figure, const ThemedStyle& style, uint32_t color, uint32_t behind,
                         int flag) const
    {
        constexpr float kLeast = 1.0f / 6;
        const auto isVisible = [&](uint32_t each) {
            return std::abs(LightnessOf(each) - LightnessOf(behind)) > kLeast;
        };
        if ((ToInteger(Value(figure, "QuickStyleVariation")) & flag) == 0 || isVisible(color))
        {
            return color;
        }
        return isVisible(style.color) ? style.color : style.theme.ColorOf(IsDark(behind) ? "lt1" : "dk1");
    }

    // Every theme has some variations, with colours and styles of their own. Numbers from 100 on mean these.
    ThemedStyle StyleOf(const Figure& figure, const Theme& theme, Style kind) const
    {
        constexpr int kVariation = 100;
        constexpr int kSameAsPage = 65534;
        const std::string_view part = kind == Style::Line ? "Line"sv : kind == Style::Fill ? "Fill"sv : "Font"sv;
        const auto numberOf = [&](std::string_view what) {
            const std::string name = "QuickStyle" + std::string(part) + std::string(what);
            return ToInteger(Value(figure, name, kind), kVariation);
        };
        const auto variation = [&](std::string_view name) {
            const int number = ToInteger(ValueOf(*m_sheet, name));
            return number >= kSameAsPage ? 0 : number;
        };
        const Xml& elements = theme.Where().Root().Find("themeElements");
        const bool isLine = IsOnlyLine(figure);

        int number = numberOf("Matrix");
        if (number >= kVariation)
        {
            const Xml& styles =
                ItemOf(FindExtension(elements, "variationStyleSchemeLst"), variation("VariationStyleIndex"));
            const std::string_view name = kind == Style::Line   ? "lineIdx"sv
                                          : kind == Style::Fill ? "fillIdx"sv
                                                                : "fontIdx"sv;
            number = ToInteger(ItemOf(styles, number - kVariation)[name], 1);
        }
        const Xml& lists = isLine ? FindExtension(elements, "fmtConnectorScheme") : elements.Find("fmtScheme");
        const Xml& fonts = FindExtension(elements, "fontStylesGroup");
        const Xml& list = kind == Style::Line   ? lists.Find("lnStyleLst")
                          : kind == Style::Fill ? lists.Find("fillStyleLst")
                          : isLine              ? fonts.Find("connectorFontStyles")
                                                : fonts.Find("fontStyles");

        constexpr std::string_view kColors[] = {"dk1",     "lt1",     "accent1", "accent2", "accent3",
                                                "accent4", "accent5", "accent6", "lt1"};
        const int color = numberOf("Color");
        const Xml& variations = FindExtension(elements.Find("clrScheme"), "variationClrSchemeLst");
        const uint32_t varied =
            ReadColor(ItemOf(ItemOf(variations, variation("VariationColorIndex")), color - kVariation), theme);
        return {.theme = theme,
                .style = ItemOf(list, number - 1),
                .color = color >= kVariation && varied != 0 ? varied : theme.ColorOf(kColors[std::clamp(color, 0, 8)])};
    }

    // --- Shapes -----------------------------------------------------------------------------------------------------

    // The part in which a master is, and its only shape
    void FindMaster(Figure& figure)
    {
        const std::string_view number = (*figure.own)["Master"];
        const std::string_view partNumber = (*figure.own)["MasterShape"];
        if (!number.empty())
        {
            for (const Xml& master : m_masters.Root().Items())
            {
                if (master["ID"] == number)
                {
                    const std::string name = m_masters.FileOf(master.Find("Rel"));
                    const Part& part = m_masterParts.try_emplace(name, m_archive, name, kMostElements).first->second;
                    figure.masterRoot = &part.Root();
                    figure.masterPart = &part;
                    const std::vector<Xml>& shapes = part.Root().Find("Shapes").Items();
                    figure.master = shapes.empty() ? nullptr : &shapes[0];
                }
            }
        }
        if (!partNumber.empty() && figure.masterRoot)
        {
            figure.master = FindShape(figure.masterRoot->Find("Shapes"), partNumber, 0);
        }
    }

    static const Xml* FindShape(const Xml& shapes, std::string_view number, int depth)
    {
        for (const Xml& shape : shapes.Items())
        {
            if (shape["ID"] == number)
            {
                return &shape;
            }
            if (const Xml* const inside =
                    depth < kDeepest ? FindShape(shape.Find("Shapes"), number, depth + 1) : nullptr)
            {
                return inside;
            }
        }
        return nullptr;
    }

    // Some layers are switched off.
    bool IsVisible(const Figure& figure) const
    {
        std::string_view layers = Value(figure, "LayerMember");
        const Xml& list = FindNamed(*m_sheet, "Section"sv, "Layer"sv);
        bool isKnown = false;
        while (!layers.empty())
        {
            const std::string_view number = layers.substr(0, layers.find(';'));
            layers.remove_prefix(std::min(number.size() + 1, layers.size()));
            for (const Xml& layer : list.Items())
            {
                if (layer["IX"] == number)
                {
                    if (ValueOf(layer, "Visible") != "0"sv)
                    {
                        return true;
                    }
                    isKnown = true;
                }
            }
        }
        return !isKnown;
    }

    void Draw(PrintedPage& page, Figure figure, int depth)
    {
        const Xml& own = *figure.own;
        if (own.Name() != "Shape"sv || own["Del"] == "1"sv || own["Type"] == "Guide"sv || depth > kDeepest)
        {
            return;
        }
        FindMaster(figure);
        if (!IsVisible(figure))
        {
            return;
        }
        // Everything in a shape is measured from its corner, which is somewhere around its pin.
        const auto lengthOf = [&](std::string_view name) { return Number(figure, name) * m_scale; };
        const float angle = Number(figure, "Angle") * 180 / kPi;
        const float x = Number(figure, "FlipX") != 0 ? -1.0f : 1.0f;
        const float y = Number(figure, "FlipY") != 0 ? -1.0f : 1.0f;
        const auto outside = page.Turned();
        page.Turn(D2D1::Matrix3x2F::Translation(-lengthOf("LocPinX"), lengthOf("LocPinY")) *
                  D2D1::Matrix3x2F::Scale(x, y) * D2D1::Matrix3x2F::Rotation(-angle) *
                  D2D1::Matrix3x2F::Translation(lengthOf("PinX"), -lengthOf("PinY")) *
                  *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
        constexpr int kBehindParts = 1;
        const bool isBehind = Number(figure, "DisplayMode", 2) == kBehindParts;
        if (isBehind)
        {
            DrawItself(page, figure);
        }
        for (const Xml& part : own.Find("Shapes").Items())
        {
            Figure inside = figure;
            inside.own = &part;
            inside.master = nullptr;
            Draw(page, inside, depth + 1);
        }
        if (!isBehind)
        {
            DrawItself(page, figure);
        }
        WriteText(page, figure);
        page.Turn(outside);
    }

    void DrawItself(PrintedPage& page, const Figure& figure)
    {
        DrawForeign(page, figure);
        const float width = Number(figure, "Width") * m_scale;
        const float height = Number(figure, "Height") * m_scale;
        const Frame frame = {std::min(width, 0.0f), std::min(-height, 0.0f), std::max(width, 0.0f),
                             std::max(-height, 0.0f)};
        const Paint paint = ReadFill(figure);
        const Pen pen = ReadLine(figure);
        // Sections with the same number belong together, and so do rows.
        std::map<int, std::array<const Xml*, 2>> sections;
        size_t which = 0;
        for (const Xml* const each : {figure.master, figure.own})
        {
            for (const Xml& item : each ? std::span(each->Items()) : std::span<const Xml>())
            {
                if (item.Name() == "Section"sv && item["N"] == "Geometry"sv)
                {
                    sections[ToInteger(item["IX"])][which] = &item;
                }
            }
            ++which;
        }
        for (const auto& [number, both] : sections)
        {
            const auto isOn = [&](std::string_view name) {
                const std::string_view value = both[1] ? ValueOf(*both[1], name) : std::string_view();
                return (value.empty() && both[0] ? ValueOf(*both[0], name) : value) == "1"sv;
            };
            if ((both[1] && (*both[1])["Del"] == "1"sv) || isOn("NoShow"))
            {
                continue;
            }
            const float radius = Number(figure, "Rounding", 0, Style::Line) * m_scale;
            const Outline drawn = ReadOutline(both, width, height);
            const Outline outline = radius > 0 ? MakeRound(drawn, radius) : drawn;
            if (!isOn("NoFill"))
            {
                page.Fill(outline, paint, frame);
            }
            if (!isOn("NoLine"))
            {
                page.Draw(outline, pen);
            }
        }
    }

    Outline ReadOutline(const std::array<const Xml*, 2>& sections, float width, float height) const
    {
        struct Row
        {
            const Xml* master = nullptr;
            const Xml* own = nullptr;
        };
        std::map<int, Row> rows;
        for (const size_t which : {size_t{0}, size_t{1}})
        {
            for (const Xml& item : sections[which] ? std::span(sections[which]->Items()) : std::span<const Xml>())
            {
                if (item.Name() == "Row"sv)
                {
                    (which == 0 ? rows[ToInteger(item["IX"])].master : rows[ToInteger(item["IX"])].own) = &item;
                }
            }
        }
        Outline outline;
        Point now{};   // in inches
        Point begin{}; // of this line
        const auto finish = [&] {
            constexpr float kNearly = 1e-4f;
            if (std::hypot(now.x - begin.x, now.y - begin.y) < kNearly)
            {
                outline.Close();
            }
        };
        const auto toPage = [&](Point point) { return Point{point.x * m_scale, -point.y * m_scale}; };
        const auto lineTo = [&](Point point) {
            outline.LineTo(toPage(point).x, toPage(point).y);
            now = point;
        };
        for (const auto& [number, row] : rows)
        {
            if (row.own && (*row.own)["Del"] == "1"sv)
            {
                continue;
            }
            const auto textOf = [&](std::string_view name) {
                const std::string_view value = row.own ? ValueOf(*row.own, name) : std::string_view();
                return value.empty() && row.master ? ValueOf(*row.master, name) : value;
            };
            const auto at = [&](std::string_view name) { return ToNumber(textOf(name)); };
            std::string_view kind = row.own ? (*row.own)["T"] : std::string_view();
            kind = kind.empty() && row.master ? (*row.master)["T"] : kind;
            // Some places are shares of the size.
            const bool isShare = kind.starts_with("Rel"sv);
            kind.remove_prefix(isShare ? 3 : 0);
            const float x = isShare ? width / m_scale : 1;
            const float y = isShare ? height / m_scale : 1;
            const Point end = {at("X") * x, at("Y") * y};
            const Point first = {at("A") * x, at("B") * y};
            const Point second = {at("C") * x, at("D") * y};
            std::vector<Point> points;
            if (kind == "MoveTo"sv)
            {
                finish();
                outline.MoveTo(toPage(end).x, toPage(end).y);
                begin = now = end;
            }
            else if (kind == "LineTo"sv || kind == "SplineStart"sv || kind == "SplineKnot"sv)
            {
                lineTo(end);
            }
            else if (kind == "CubBezTo"sv)
            {
                outline.CurveTo(toPage(first), toPage(second), toPage(end));
                now = end;
            }
            else if (kind == "QuadBezTo"sv)
            {
                outline.CurveTo(toPage(first), toPage(end));
                now = end;
            }
            else if (kind == "ArcTo"sv)
            {
                // How far its middle is away from the straight line
                const float length = std::hypot(end.x - now.x, end.y - now.y);
                const float bow = length > 0 ? at("A") / length : 0;
                const Point middle = {(now.x + end.x) / 2 + (end.y - now.y) * bow,
                                      (now.y + end.y) / 2 - (end.x - now.x) * bow};
                AddCircle(points, now, middle, end);
            }
            else if (kind == "EllipticalArcTo"sv)
            {
                AddEllipticalArc(points, now, first, end, at("C"), at("D"));
            }
            else if (kind == "Ellipse"sv)
            {
                // Its middle, and the ends of both axes
                finish();
                const Point one = {first.x - end.x, first.y - end.y};
                const Point other = {second.x - end.x, second.y - end.y};
                for (int i = 0; i < 2 * kPoints; ++i)
                {
                    const float turn = kPi * static_cast<float>(i) / kPoints;
                    const float cosine = std::cos(turn);
                    const float sine = std::sin(turn);
                    const Point place =
                        toPage({end.x + one.x * cosine + other.x * sine, end.y + one.y * cosine + other.y * sine});
                    i == 0 ? outline.MoveTo(place.x, place.y) : outline.LineTo(place.x, place.y);
                }
                outline.Close();
                begin = now = {NAN, NAN};
            }
            else if (kind == "NURBSTo"sv)
            {
                AddNurbs(points, now, end, at("A"), at("B"), at("C"), at("D"), ReadNumbers(textOf("E")),
                         width / m_scale, height / m_scale);
            }
            else if (kind == "PolylineTo"sv)
            {
                const std::vector<float> numbers = ReadNumbers(textOf("A"));
                const float wide = numbers.size() > 1 && numbers[0] == 0 ? width / m_scale : 1;
                const float high = numbers.size() > 1 && numbers[1] == 0 ? height / m_scale : 1;
                for (size_t i = 2; i + 1 < numbers.size(); i += 2)
                {
                    points.push_back({numbers[i] * wide, numbers[i + 1] * high});
                }
                points.push_back(end);
            }
            std::ranges::for_each(points, lineTo);
        }
        finish();
        return outline;
    }

    // The formula has the degree, how the places are measured, and all points between the first and the last one.
    static void AddNurbs(std::vector<Point>& points, Point first, Point last, float lastKnot, float lastWeight,
                         float firstKnot, float firstWeight, const std::vector<float>& formula, float width,
                         float height)
    {
        if (formula.size() < 4)
        {
            points.push_back(last);
            return;
        }
        const auto degree = static_cast<int>(formula[1]);
        const float x = formula[2] == 0 ? width : 1;
        const float y = formula[3] == 0 ? height : 1;
        std::vector<WeightedPoint> attractors = {{first, firstKnot, firstWeight}};
        for (size_t i = 4; i + 3 < formula.size(); i += 4)
        {
            attractors.push_back({{formula[i] * x, formula[i + 1] * y}, formula[i + 2], formula[i + 3]});
        }
        std::vector<float> knots;
        std::ranges::transform(attractors, std::back_inserter(knots), &WeightedPoint::knot);
        knots.push_back(lastKnot);
        attractors.push_back({last, lastKnot, lastWeight});
        knots.push_back(formula[0]); // and as often as it is needed
        AddSpline(points, attractors, std::move(knots), degree);
    }

    Paint ReadFill(const Figure& figure) const
    {
        const std::string_view pattern = Value(figure, "FillPattern", Style::Fill);
        const int kind = pattern == kThemed ? 1 : ToInteger(pattern, 1);
        if (kind == 0)
        {
            return {};
        }
        const std::string_view foreground = Value(figure, "FillForegnd", Style::Fill);
        const bool isFading = Value(figure, "FillGradientEnabled", Style::Fill) == "1"sv;
        if (foreground == kThemed && !isFading)
        {
            const Theme& theme = *ThemeOf(figure);
            const ThemedStyle style = StyleOf(figure, theme, Style::Fill);
            if (auto paint = lc::ReadFill(style.style, {m_archive, theme.Where(), theme}, style.color))
            {
                return *paint;
            }
            return {.color = style.color};
        }
        const auto colorOf = [&](std::string_view name, std::string_view transparency) {
            const uint32_t color = ToColorOf(Value(figure, name, Style::Fill));
            return WithTransparency(color != 0 ? color : kPaper, Number(figure, transparency, 0, Style::Fill));
        };
        const uint32_t color = colorOf("FillForegnd", "FillForegndTrans");
        if (isFading)
        {
            Paint paint{.angle = -Number(figure, "FillGradientAngle", 0, Style::Fill) * 180 / kPi,
                        .isRound = Number(figure, "FillGradientDir", 0, Style::Fill) != 0};
            constexpr int kMostStops = 20;
            for (int i = 0; i < kMostStops; ++i)
            {
                const uint32_t stop = ToColorOf(RowValue(figure, "FillGradient", i, "GradientStopColor", Style::Fill));
                if (stop != 0)
                {
                    const auto valueOf = [&](std::string_view name) {
                        return ToNumber(RowValue(figure, "FillGradient", i, name, Style::Fill));
                    };
                    paint.stops.push_back(
                        {valueOf("GradientStopPosition"), WithTransparency(stop, valueOf("GradientStopColorTrans"))});
                }
            }
            if (paint.stops.size() > 1)
            {
                std::ranges::stable_sort(paint.stops, {}, &Paint::Stop::place);
                return paint;
            }
        }
        constexpr int kFirstGradient = 25;
        if (kind == 1)
        {
            return {.color = color};
        }
        const uint32_t other = colorOf("FillBkgnd", "FillBkgndTrans");
        if (kind < kFirstGradient)
        {
            return {.color = MixInk(color, other, 0.5f)};
        }
        // The first colour is at the left, in the middle, above, or in a corner, and the other one where it ends.
        const bool isAcross = kind >= 25 && kind <= 27;
        const bool isDown = kind >= 28 && kind <= 30;
        const bool isBetween = kind == 26 || kind == 29;
        const bool isReverse = kind == 27 || kind == 30;
        Paint paint{.stops = {{0, isReverse ? other : color}, {1, isReverse ? color : other}},
                    .angle = isAcross ? 0.0f : 90.0f,
                    .isRound = !isAcross && !isDown};
        if (isBetween)
        {
            paint.stops = {{0, other}, {0.5f, color}, {1, other}};
        }
        return paint;
    }

    Pen ReadLine(const Figure& figure) const
    {
        const std::string_view pattern = Value(figure, "LinePattern", Style::Line);
        const std::string_view color = Value(figure, "LineColor", Style::Line);
        const std::string_view weight = Value(figure, "LineWeight", Style::Line);
        const int kind = pattern == kThemed ? 1 : ToInteger(pattern, 1);
        if (kind == 0)
        {
            return {};
        }
        constexpr float kUsual = 0.01f;
        Pen pen{.color = 0xff000000, .width = kUsual * kInch};
        if (color == kThemed || weight == kThemed || pattern == kThemed)
        {
            const Theme& theme = *ThemeOf(figure);
            const ThemedStyle style = StyleOf(figure, theme, Style::Line);
            pen.color = style.color;
            pen = ReadPen(style.style, {m_archive, theme.Where(), theme}, style.color).value_or(pen);
            constexpr int kLine = 4;
            pen.color = MakeVisible(figure, style, pen.color, kPaper, kLine);
        }
        if (color != kThemed && !color.empty())
        {
            pen.color = WithTransparency(ToColorOf(color), Number(figure, "LineColorTrans", 0, Style::Line));
        }
        if (weight != kThemed && !weight.empty())
        {
            pen.width = ToNumber(weight, kUsual) * kInch;
        }
        if (pattern != kThemed && !pattern.empty())
        {
            const bool isDotted = kind == 3 || kind == 10 || kind == 17 || kind == 23;
            pen.dashes = kind == 1 ? Pen::Dashes::None : isDotted ? Pen::Dashes::Dots : Pen::Dashes::Dashes;
        }
        pen.width = std::clamp(pen.width, 0.25f, 100.0f);
        const auto hasArrow = [&](std::string_view name) {
            const std::string_view arrow = Value(figure, name, Style::Line);
            return !arrow.empty() && arrow != "0"sv && arrow != kThemed;
        };
        pen.hasFirstArrow = hasArrow("BeginArrow");
        pen.hasLastArrow = hasArrow("EndArrow");
        return pen;
    }

    // A picture that came from somewhere else. Many shapes can show the same one.
    void DrawForeign(PrintedPage& page, const Figure& figure)
    {
        for (const auto& [shape, part] :
             {std::pair(figure.own, figure.part), std::pair(figure.master, figure.masterPart)})
        {
            const Xml* const found = shape && part ? &shape->Find("ForeignData") : nullptr;
            const std::string name = found ? part->FileOf(found->Find("Rel")) : std::string();
            if (name.empty())
            {
                continue;
            }
            const float left = Number(figure, "ImgOffsetX") * m_scale;
            const float bottom = -Number(figure, "ImgOffsetY") * m_scale;
            const Frame frame = {left, bottom - Number(figure, "ImgHeight", Number(figure, "Height")) * m_scale,
                                 left + Number(figure, "ImgWidth", Number(figure, "Width")) * m_scale, bottom};
            const float longer = std::max({frame.Width(), frame.Height(), 1.0f});
            constexpr float kSharp = 4; // pixels for every point, with which it can also become larger than it is
            constexpr float kMost = 1600;
            const int size = static_cast<int>(std::clamp(kSharp * longer, 64.0f, kMost));
            const auto [loaded, isNew] = m_pictures.try_emplace({name, size});
            loaded->second = isNew ? LoadPicture(m_archive, name, size) : loaded->second;
            page.DrawPicture(loaded->second, frame);
            return;
        }
    }

    // --- Texts ------------------------------------------------------------------------------------------------------

    std::wstring FontOf(const Figure& figure, std::string_view name) const
    {
        if (name == kThemed)
        {
            return ThemeOf(figure)->Font(false);
        }
        const bool isNumber = !name.empty() && name.find_first_not_of("0123456789") == name.npos;
        const Xml& faces = m_document.Root().Find("FaceNames");
        for (const Xml& face : isNumber ? std::span(faces.Items()) : std::span<const Xml>())
        {
            if (face["ID"] == name)
            {
                const std::string_view own = face["NameU"];
                return FromXml(own.empty() ? face["Name"] : own);
            }
        }
        return name.empty() || isNumber ? L"Arial" : FromXml(name);
    }

    Letters ReadLetters(const Figure& figure, int row) const
    {
        const auto valueOf = [&](std::string_view name) { return RowValue(figure, "Character", row, name); };
        const int style = ToInteger(valueOf("Style"));
        const std::string_view own = valueOf("Color");
        uint32_t color = own == kThemed || own.empty() ? 0xff000000 : ToColorOf(own);
        if (own == kThemed)
        {
            const ThemedStyle themed = StyleOf(figure, *ThemeOf(figure), Style::Text);
            const uint32_t described = ReadColor(themed.style.Find("color"), themed.theme, themed.color);
            const Paint paper = IsOnlyLine(figure) ? Paint() : ReadFill(figure);
            const uint32_t behind = !paper.stops.empty() ? paper.stops[0].color : paper.color;
            constexpr int kText = 2;
            color = MakeVisible(figure, themed, described != 0 ? described : themed.color,
                                behind >> 24 != 0 ? behind : kPaper, kText);
        }
        const float raised = ToNumber(valueOf("Pos"));
        constexpr float kUsual = 1.0f / 6;
        return {.font = FontOf(figure, valueOf("Font")),
                .size = std::clamp(ToNumber(valueOf("Size"), kUsual) * kInch, 0.5f, 2000.0f),
                .color = color,
                .isBold = (style & 1) != 0,
                .isItalic = (style & 2) != 0,
                .isUnderlined = (style & 4) != 0,
                .isStruck = valueOf("Strikethru") == "1"sv,
                .isCapital = valueOf("Case") == "1"sv,
                .isSmallCapital = (style & 8) != 0,
                .raised = raised == 1   ? 0.33f
                          : raised == 2 ? -0.14f
                                        : 0,
                .smaller = raised == 0 ? 1 : 0.66f};
    }

    Paragraph ReadParagraph(const Figure& figure, int row) const
    {
        const auto valueOf = [&](std::string_view name) { return RowValue(figure, "Paragraph", row, name); };
        const auto lengthOf = [&](std::string_view name) { return ToNumber(valueOf(name)) * kInch; };
        const int side = ToInteger(valueOf("HorzAlign"), 1);
        const float line = ToNumber(valueOf("SpLine"), -1.2f);
        Paragraph paragraph{.side = side == 0   ? Side::Left
                                    : side == 2 ? Side::Right
                                    : side == 3 ? Side::Both
                                                : Side::Middle,
                            .left = lengthOf("IndLeft"),
                            .right = lengthOf("IndRight"),
                            .first = lengthOf("IndFirst"),
                            .before = lengthOf("SpBefore"),
                            .after = lengthOf("SpAfter")};
        // Below 0, it is a share of the size, in which the usual space is already there.
        constexpr float kUsual = 1.2f;
        paragraph.lineHeight = line < 0 ? LineHeight{LineHeight::Kind::Times, std::max(-line / kUsual, 0.1f)}
                                        : LineHeight{LineHeight::Kind::Exactly, std::max(line * kInch, 0.5f)};
        return paragraph;
    }

    void WriteText(PrintedPage& page, const Figure& figure)
    {
        const Xml& own = figure.own->Find("Text");
        const Xml& text = own.IsNothing() && figure.master ? figure.master->Find("Text") : own;
        if (text.IsNothing() || Value(figure, "HideText") == "1"sv)
        {
            return;
        }
        // Elements between the letters tell from where on they look different.
        std::vector<Block> blocks;
        int letters = 0;
        int row = 0;
        const auto begin = [&] { blocks.push_back({.paragraph = ReadParagraph(figure, row)}); };
        const auto add = [&](std::string_view part) {
            std::wstring wide = FromXml(part);
            std::erase(wide, L'\r');
            for (size_t place = 0; place <= wide.size() && !wide.empty();)
            {
                if (blocks.empty())
                {
                    begin();
                }
                const size_t end = std::min(wide.find(L'\n', place), wide.size());
                Paragraph& paragraph = *blocks.back().paragraph;
                const Letters look = ReadLetters(figure, letters);
                if (end > place)
                {
                    paragraph.pieces.push_back({.text = wide.substr(place, end - place), .letters = look});
                }
                paragraph.end = look;
                if (end < wide.size())
                {
                    begin();
                }
                place = end + 1;
            }
        };
        add(text.WholeText());
        for (const Xml& item : text.Items())
        {
            if (item.Name() == "cp"sv)
            {
                letters = ToInteger(item["IX"]);
            }
            else if (item.Name() == "pp"sv)
            {
                row = ToInteger(item["IX"]);
                if (!blocks.empty() && blocks.back().paragraph->pieces.empty())
                {
                    blocks.back().paragraph = ReadParagraph(figure, row);
                }
            }
            else if (item.Name() == "fld"sv)
            {
                add(item.WholeText());
            }
            add(item.TextBehind());
        }
        // An end of a line behind everything does not count.
        while (!blocks.empty() && blocks.back().paragraph->pieces.empty())
        {
            blocks.pop_back();
        }
        if (blocks.empty())
        {
            return;
        }
        PutText(page, figure, std::move(blocks));
    }

    bool IsOnlyLine(const Figure& figure) const { return !Value(figure, "BeginX").empty(); }

    // It has a place of its own around the shape, which can be turned as well.
    void PutText(PrintedPage& page, const Figure& figure, std::vector<Block> blocks)
    {
        const float wide = Number(figure, "Width");
        const float high = Number(figure, "Height");
        const float width = Number(figure, "TxtWidth", wide) * m_scale;
        const float height = Number(figure, "TxtHeight", high) * m_scale;
        const float x = Number(figure, "TxtPinX", wide / 2) * m_scale;
        const float y = Number(figure, "TxtPinY", high / 2) * m_scale;
        const float left = Number(figure, "TxtLocPinX", width / m_scale / 2) * m_scale;
        const float bottom = Number(figure, "TxtLocPinY", height / m_scale / 2) * m_scale;
        const auto outside = page.Turned();
        const bool isInMirror = outside._11 * outside._22 < outside._12 * outside._21;
        // Letters are never mirrored.
        page.Turn(D2D1::Matrix3x2F::Translation(-left, bottom) * D2D1::Matrix3x2F::Scale(isInMirror ? -1.0f : 1.0f, 1) *
                  D2D1::Matrix3x2F::Rotation(-Number(figure, "TxtAngle") * 180 / kPi) *
                  D2D1::Matrix3x2F::Translation(x, -y) * *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
        const auto marginOf = [&](std::string_view name) { return Number(figure, name, 0, Style::Text) * kInch; };
        const Frame frame = {marginOf("LeftMargin"), -height + marginOf("TopMargin"), width - marginOf("RightMargin"),
                             -marginOf("BottomMargin")};
        // Lines without a width of their own have no space for letters, which stay beside each other all the same.
        constexpr float kNarrow = 9;
        const bool isWrapped = frame.Width() > kNarrow;
        for (Block& block : blocks)
        {
            block.paragraph->isWrapped = isWrapped;
        }
        const Side across = blocks[0].paragraph->side;
        const int number = ToInteger(Value(figure, "VerticalAlign", Style::Text), 1);
        const Side down = number == 0 ? Side::Left : number == 2 ? Side::Right : Side::Middle;
        const LaidText text(m_typesetter, std::move(blocks), frame.Width());
        const auto placeOf = [](Side side, float first, float last, float length) {
            const float unused = last - first - length;
            return first + (side == Side::Right ? unused : side == Side::Middle ? unused / 2 : 0);
        };
        const float textLeft = placeOf(across, frame.left, frame.right, text.Width());
        const float textTop = placeOf(down, frame.top, frame.bottom, text.Height());
        page.Fill(Frame{textLeft, textTop, textLeft + text.Width(), textTop + text.Height()},
                  WithTransparency(ToMarker(Value(figure, "TextBkgnd", Style::Text)),
                                   Number(figure, "TextBkgndTrans", 0, Style::Text)));
        text.Draw(page, frame, down);
        page.Turn(outside);
    }

    const ZipFile& m_archive;
    Part m_document;
    Part m_pages;
    Part m_masters;
    std::list<Part> m_parts;
    std::map<std::string, Part> m_masterParts;
    std::map<std::pair<std::string, int>, std::shared_ptr<const Picture>> m_pictures; // by their size
    std::vector<NumberedTheme> m_themes;
    Typesetter m_typesetter;
    const Xml* m_sheet = nullptr;
    float m_scale = kInch;
};

} // namespace

bool IsDiagram(const ZipFile& archive) noexcept
{
    return archive.Find(kDocument) != nullptr;
}

std::unique_ptr<PictureReader> OpenDiagram(const ZipFile& archive)
{
    return DiagramReader(archive).Read();
}

} // namespace lc
