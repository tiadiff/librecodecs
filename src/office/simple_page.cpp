#include "pch.h"

#include "office/simple_page.h"
#include "office/outlines.h"

#include <numbers>

namespace lc
{

Block MakeLine(std::wstring text, float size, uint32_t color, bool isBold, Side side, size_t most)
{
    text.resize(std::min(text.size(), most));
    const Letters letters = {.font = L"Segoe UI", .size = size, .color = color, .isBold = isBold};
    Block block;
    block.paragraph = Paragraph{.end = letters, .side = side};
    if (!text.empty())
    {
        block.paragraph->pieces.push_back({.text = std::move(text), .letters = letters});
    }
    return block;
}

std::vector<Block> MakeList(Block block)
{
    std::vector<Block> blocks;
    blocks.push_back(std::move(block));
    return blocks;
}

// The first letters of the first and the last name
static std::wstring ToInitials(const std::wstring& name)
{
    std::wstring initials;
    size_t last = name.npos;
    for (size_t i = 0; i < name.size(); ++i)
    {
        const bool isBegin = i == 0 || name[i - 1] == L' ' || name[i - 1] == L'"' || name[i - 1] == L'(';
        if (isBegin && IsCharAlphaW(name[i]))
        {
            initials = initials.empty() ? std::wstring(1, name[i]) : initials;
            last = i;
        }
    }
    initials += last != name.npos && last > 0 && initials.size() == 1 ? std::wstring(1, name[last]) : L"";
    CharUpperW(initials.data());
    return initials;
}

// Its middle, as wide as it is high
static std::shared_ptr<const Picture> CutSquare(const Picture& picture)
{
    const int side = std::min(picture.width, picture.height);
    const int left = (picture.width - side) / 2;
    const int top = (picture.height - side) / 3; // The face is rather above the middle.
    auto square = std::make_shared<Picture>(Picture{.width = side, .height = side, .hasAlpha = picture.hasAlpha});
    for (int row = 0; row < side; ++row)
    {
        const auto begin = picture.pixels.begin() + 4 * (ptrdiff_t{picture.width} * (top + row) + left);
        square->pixels.insert(square->pixels.end(), begin, begin + 4 * ptrdiff_t{side});
    }
    return square;
}

void DrawPerson(PrintedPage& page, Typesetter& typesetter, const Frame& frame, const std::wstring& name,
                const std::shared_ptr<const Picture>& photo)
{
    constexpr uint32_t kColors[] = {0xff4f6bed, 0xff038387, 0xff8764b8, 0xffca5010,
                                    0xff498205, 0xffc239b3, 0xff005b70, 0xffa4262c};
    uint32_t sum = 0;
    std::ranges::for_each(name, [&](wchar_t letter) { sum = sum * 31 + letter; });
    Outline circle;
    AddArc(circle, {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2}, frame.Width() / 2,
           frame.Height() / 2, 0, 2 * std::numbers::pi_v<float>, true);
    circle.Close();
    if (photo && photo->width > 0 && photo->height > 0)
    {
        page.Fill(circle, {.picture = CutSquare(*photo)}, frame);
        return;
    }
    page.Fill(circle, {.color = kColors[sum % std::size(kColors)]}, frame);
    constexpr float kShare = 0.38f; // of the circle, for its letters
    const float size = frame.Height() * kShare;
    LaidText(typesetter, MakeList(MakeLine(ToInitials(name), size, 0xffffffff, true, Side::Middle)), frame.Width())
        .Draw(page, frame, Side::Middle);
}

std::wstring WriteDay(const SYSTEMTIME& date)
{
    std::array<wchar_t, 80> text{};
    const int length = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &date, nullptr, text.data(),
                                       static_cast<int>(text.size()), nullptr);
    return length > 0 ? text.data() : L"";
}

std::wstring WriteTime(const SYSTEMTIME& date)
{
    std::array<wchar_t, 80> text{};
    const int length = GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &date, nullptr, text.data(),
                                       static_cast<int>(text.size()));
    return length > 0 ? text.data() : L"";
}

} // namespace lc
