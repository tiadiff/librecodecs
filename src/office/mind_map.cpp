#include "pch.h"

#include "office/mind_map.h"
#include "common/xml.h"
#include "office/bytes.h"
#include "office/outlines.h"
#include "office/simple_page.h"

#include <charconv>
#include <deque>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

struct Topic
{
    std::wstring text;
    uint32_t ink = 0; // 0 if nobody has chosen a colour
    uint32_t paper = 0;
    uint32_t branch = 0; // the line that leads to it
    bool isFolded = false;
    bool isLeft = false;
    std::vector<Topic> topics; // that belong to it

    // Where it is
    std::optional<LaidText> laid;
    float width = 0;
    float height = 0;
    float all = 0; // with everything that belongs to it
};

// --- Reading --------------------------------------------------------------------------------------------------------

constexpr int kDeepest = 100;

// Written like #rrggbb. 0 if it is something else.
uint32_t ToColor(std::string_view text) noexcept
{
    constexpr size_t kLength = 7;
    uint32_t color = 0;
    const bool isColor =
        text.size() == kLength && text[0] == '#' &&
        std::from_chars(text.data() + 1, text.data() + kLength, color, 16).ptr == text.data() + kLength;
    return isColor ? 0xff000000 | color : 0;
}

// The words in something that was written for a browser
void AddWords(const Xml& element, std::wstring& text, int depth)
{
    if (depth > kDeepest || element.Name() == "head"sv || element.Name() == "style"sv)
    {
        return;
    }
    const auto add = [&](std::string_view words) {
        for (const wchar_t letter : FromXml(words))
        {
            const bool isSpace = letter == L' ' || letter == L'\n' || letter == L'\r' || letter == L'\t';
            if (!isSpace || (!text.empty() && text.back() != L' '))
            {
                text += isSpace ? L' ' : letter;
            }
        }
    };
    add(element.WholeText());
    for (const Xml& item : element.Items())
    {
        add(item.Name() == "p"sv || item.Name() == "br"sv || item.Name() == "li"sv ? " "sv : ""sv);
        AddWords(item, text, depth + 1);
        add(item.TextBehind());
    }
}

// Some of these programs write their texts for a browser.
std::wstring WithoutTags(std::wstring text)
{
    for (size_t begin = text.find(L'<'); begin != text.npos; begin = text.find(L'<', begin))
    {
        const size_t end = text.find(L'>', begin);
        const wchar_t next = begin + 1 < text.size() ? text[begin + 1] : L' ';
        if (end == text.npos)
        {
            break;
        }
        if (next == L'/' || (next < 128 && isalpha(next) != 0))
        {
            text.erase(begin, end + 1 - begin);
        }
        else
        {
            ++begin;
        }
    }
    return text;
}

Topic ReadTopic(const Xml& node, int depth)
{
    Topic topic{.text = FromXml(node["TEXT"]),
                .ink = ToColor(node["COLOR"]),
                .paper = ToColor(node["BACKGROUND_COLOR"]),
                .isFolded = node["FOLDED"] == "true"sv,
                .isLeft = node["POSITION"] == "left"sv || node["POSITION"] == "top_or_left"sv};
    if (topic.text.starts_with(L"<html"))
    {
        topic.text = WithoutTags(topic.text);
        std::erase(topic.text, L'\r');
        std::ranges::replace(topic.text, L'\n', L' ');
        const auto isSecond = [](wchar_t one, wchar_t other) { return one == L' ' && other == L' '; };
        const auto rest = std::ranges::unique(topic.text, isSecond);
        topic.text.erase(rest.begin(), rest.end());
    }
    for (const Xml& item : node.Items())
    {
        if (item.Name() == "node"sv && depth < kDeepest)
        {
            topic.topics.push_back(ReadTopic(item, depth + 1));
        }
        else if (item.Name() == "edge"sv)
        {
            topic.branch = ToColor(item["COLOR"]);
        }
        else if (item.Name() == "richcontent"sv && item["TYPE"] == "NODE"sv)
        {
            AddWords(item, topic.text, 0);
        }
    }
    return topic;
}

// --- Drawing --------------------------------------------------------------------------------------------------------

// The first thought is in the middle, and all others are on both sides of it, each beside the one to which it belongs.
class MindMapWriter
{
public:
    explicit MindMapWriter(Topic root) : m_root(std::move(root)) { LeaveOut(); }

    std::unique_ptr<PrintedPage> Write()
    {
        constexpr float kMargin = 26;
        Lay(m_root, 0);
        const float left = Measure(true);
        const float right = Measure(false);
        const auto widest = [&](bool isLeft) { return Reach(m_root, isLeft, 0); };
        const float toLeft = widest(true);
        const float width = toLeft + m_root.width + widest(false) + 2 * kMargin;
        const float height = std::max({left, right, m_root.height}) + 2 * kMargin;
        auto page = std::make_unique<PrintedPage>(width, height);
        const float x = kMargin + toLeft;
        const float middle = height / 2;
        for (const bool isLeft : {false, true})
        {
            DrawTopics(*page, m_root, isLeft, isLeft ? x : x + m_root.width, middle, isLeft ? left : right, 0, 0);
        }
        DrawTopic(*page, m_root, x, middle, 0, m_root.ink != 0 && m_root.paper == 0 ? m_root.ink : 0xff34495e);
        return page;
    }

private:
    static constexpr float kAcross = 30; // between a topic and those that belong to it
    static constexpr float kDown = 6;

    // Nobody can read a map with thousands of thoughts in a small picture. So those that are far away from the first
    // one are left out, and so is what somebody has folded, as long as there is enough to see.
    void LeaveOut()
    {
        constexpr size_t kEnough = 8;
        constexpr size_t kMost = 90;
        const auto keep = [&](bool isFolding, bool isCutting) {
            size_t count = 1;
            std::deque<Topic*> next = {&m_root};
            while (!next.empty())
            {
                Topic& topic = *next.front();
                next.pop_front();
                const bool isHidden =
                    (isFolding && topic.isFolded && &topic != &m_root) || count + topic.topics.size() > kMost;
                if (isHidden && isCutting)
                {
                    topic.topics.clear();
                }
                for (Topic& each : topic.topics)
                {
                    if (!isHidden)
                    {
                        next.push_back(&each);
                        ++count;
                    }
                }
            }
            return count;
        };
        // One with more than that on the first level still shows the first ones.
        if (m_root.topics.size() >= kMost)
        {
            m_root.topics.resize(kMost / 2);
        }
        keep(keep(true, false) >= kEnough, true);
        // Some programs do not say on which side something is.
        constexpr size_t kOneSide = 4;
        std::vector<Topic>& first = m_root.topics;
        if (first.size() >= kOneSide && std::ranges::none_of(first, &Topic::isLeft))
        {
            std::for_each(first.begin() + static_cast<ptrdiff_t>((first.size() + 1) / 2), first.end(),
                          [](Topic& topic) { topic.isLeft = true; });
        }
    }

    void Lay(Topic& topic, int depth)
    {
        const float size = depth == 0 ? 17.0f : depth == 1 ? 13.0f : 11.0f;
        const float widest = depth == 0 ? 190.0f : depth == 1 ? 160.0f : 175.0f;
        constexpr size_t kMost = 140; // letters
        const bool isDark = depth == 0 && topic.paper == 0;
        const uint32_t ink = isDark ? 0xffffffff : topic.ink != 0 ? topic.ink : kInk;
        const auto lay = [&](float width, Side side) {
            topic.laid.emplace(m_typesetter, MakeList(MakeLine(topic.text, size, ink, depth == 0, side, kMost)), width);
        };
        lay(widest, Side::Left);
        if (depth == 0)
        {
            lay(std::min(topic.laid->Width() + 1, widest), Side::Middle);
        }
        const float padding = PaddingOf(depth);
        topic.width = std::max(topic.laid->Width(), 8.0f) + 2 * padding;
        topic.height = topic.laid->Height() + padding;
        for (Topic& each : topic.topics)
        {
            Lay(each, depth + 1);
        }
        topic.all = std::max(topic.height, SumOf(topic, depth == 0, false));
    }

    static float PaddingOf(int depth) noexcept { return depth == 0 ? 14.0f : depth == 1 ? 8.0f : 3.0f; }

    // How high everything is that belongs to a topic. With the first one, both sides are counted for themselves.
    static float SumOf(const Topic& topic, bool isFirst, bool isLeft) noexcept
    {
        float sum = 0;
        for (const Topic& each : topic.topics)
        {
            sum += !isFirst || each.isLeft == isLeft ? each.all + kDown : 0;
        }
        return std::max(sum - kDown, 0.0f);
    }

    float Measure(bool isLeft) const noexcept { return SumOf(m_root, true, isLeft); }

    // How far it goes to one side
    static float Reach(const Topic& topic, bool isLeft, int depth) noexcept
    {
        float farthest = 0;
        for (const Topic& each : topic.topics)
        {
            if (depth > 0 || each.isLeft == isLeft)
            {
                farthest = std::max(farthest, kAcross + each.width + Reach(each, isLeft, depth + 1));
            }
        }
        return farthest;
    }

    // Those that belong to a topic, whose edge is at x
    void DrawTopics(PrintedPage& page, const Topic& topic, bool isLeft, float x, float middle, float height, int depth,
                    uint32_t color)
    {
        constexpr std::array<uint32_t, 8> kColors = {0xff2e86de, 0xff10ac84, 0xffee5253, 0xffff9f43,
                                                     0xff8854d0, 0xff01a3a4, 0xffc44569, 0xff576574};
        float top = middle - height / 2;
        for (size_t i = 0; i < topic.topics.size(); ++i)
        {
            const Topic& each = topic.topics[i];
            if (depth == 0 && each.isLeft != isLeft)
            {
                continue;
            }
            const uint32_t own = each.branch != 0 ? each.branch : depth == 0 ? kColors[i % kColors.size()] : color;
            const float y = top + each.all / 2;
            const float edge = isLeft ? x - kAcross : x + kAcross;
            const float half = (x + edge) / 2;
            // Topics that are only words stand on their line.
            const float from = depth > 1 ? middle + topic.height / 2 : middle;
            const float to = depth > 0 ? y + each.height / 2 : y;
            Outline line;
            line.TraceFrom(x, from);
            line.CurveTo({half, from}, {half, to}, {edge, to});
            page.Draw(std::move(line), {.color = own, .width = depth == 0 ? 2.2f : 1.3f});
            DrawTopic(page, each, isLeft ? edge - each.width : edge, y, depth + 1, own);
            const float end = isLeft ? edge - each.width : edge + each.width;
            DrawTopics(page, each, isLeft, end, y, SumOf(each, false, false), depth + 1, own);
            top += each.all + kDown;
        }
    }

    static void DrawTopic(PrintedPage& page, const Topic& topic, float left, float middle, int depth, uint32_t color)
    {
        const Frame frame = {left, middle - topic.height / 2, left + topic.width, middle + topic.height / 2};
        const float padding = PaddingOf(depth);
        if (depth < 2)
        {
            const uint32_t pale = 0xff000000 | Mix(color, 0xffffff, 0.88f);
            const uint32_t paper = topic.paper != 0 ? topic.paper : depth == 0 ? color : pale;
            const Outline outline = MakeNamedOutline("roundRect", frame, {}).outline;
            page.Fill(outline, {.color = paper}, frame);
            page.Draw(outline, {.color = color, .width = depth == 0 ? 0.0f : 1.4f});
        }
        else
        {
            page.Fill(frame, topic.paper);
            page.DrawLine({frame.left, frame.bottom}, {frame.right, frame.bottom}, {.color = color, .width = 1.3f});
        }
        topic.laid->Draw(page, {left + padding, frame.top, frame.right - padding, frame.bottom}, Side::Middle);
    }

    static uint32_t Mix(uint32_t one, uint32_t other, float share) noexcept
    {
        uint32_t mixed = 0;
        for (const int shift : {0, 8, 16})
        {
            const auto first = static_cast<float>(one >> shift & 255);
            const auto second = static_cast<float>(other >> shift & 255);
            mixed |= static_cast<uint32_t>(first + (second - first) * share) << shift;
        }
        return mixed;
    }

    Topic m_root;
    Typesetter m_typesetter;
};

// --- Lists ----------------------------------------------------------------------------------------------------------

void AddOutline(const Xml& element, int depth, std::vector<Block>& blocks)
{
    constexpr size_t kMost = 90; // More are not on a page.
    constexpr float kStep = 18;
    for (const Xml& item : element.Items())
    {
        if (item.Name() != "outline"sv || blocks.size() >= kMost || depth > kDeepest)
        {
            continue;
        }
        const std::string_view name = item["text"].empty() ? item["title"] : item["text"];
        const bool isFirst = depth == 0;
        Block block = MakeLine((isFirst ? L"" : L"\u2022  ") + WithoutTags(FromXml(name)), isFirst ? 12.5f : 11.0f,
                               kInk, isFirst && !item.Items().empty(), Side::Left, 200);
        block.paragraph->left = static_cast<float>(std::min(depth, 12)) * kStep;
        block.paragraph->before = isFirst ? 7.0f : 2.0f;
        blocks.push_back(std::move(block));
        AddOutline(item, depth + 1, blocks);
    }
}

std::unique_ptr<PictureReader> OpenOutline(const Xml& root)
{
    constexpr Frame kPaper = {0, 0, 595.3f, 841.9f}; // A4
    constexpr float kMargin = 46;
    std::vector<Block> blocks;
    AddOutline(root.Find("body"), 0, blocks);
    Require(!blocks.empty());
    const std::wstring title = FromXml(root.Find("head").Find("title").Text());
    if (!title.empty())
    {
        Block block = MakeLine(title, 19, kInk, true);
        block.paragraph->after = 8;
        blocks.insert(blocks.begin(), std::move(block));
    }
    auto page = std::make_unique<PrintedPage>(kPaper.right, kPaper.bottom);
    Typesetter typesetter;
    Flow flow(typesetter, kPaper, {kMargin, kMargin, kPaper.right - kMargin, kPaper.bottom - kMargin}, kMargin,
              kPaper.bottom - kMargin);
    flow.Put(blocks);
    flow.Draw(*page, 0, 0);
    return page;
}

} // namespace

bool IsMindMap(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    const std::string_view root = NameOfRoot(text);
    return root == "opml"sv || (root == "map"sv && text.find("version"sv) != text.npos);
}

std::unique_ptr<PictureReader> OpenMindMap(const std::vector<uint8_t>& file)
{
    const Xml root = Xml::Parse({reinterpret_cast<const char*>(file.data()), file.size()});
    if (root.Name() == "opml"sv)
    {
        return OpenOutline(root);
    }
    const Xml& first = root.Find("node");
    Require(!first.IsNothing());
    return MindMapWriter(ReadTopic(first, 0)).Write();
}

} // namespace lc
