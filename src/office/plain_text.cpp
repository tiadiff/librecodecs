#include "pch.h"

#include "office/plain_text.h"
#include "office/flow.h"

namespace lc
{

std::unique_ptr<PictureReader> OpenPlainText(std::wstring_view text)
{
    constexpr std::wstring_view kSpace(L" \t\r\n\0", 5);
    constexpr size_t kMost = 10'000; // letters, of which most have no space
    if (text.find_first_not_of(kSpace) == text.npos)
    {
        return nullptr;
    }
    text = text.substr(0, kMost);
    const Letters letters{.font = L"Segoe UI", .size = 11};
    std::vector<Block> blocks;
    while (!text.empty())
    {
        const std::wstring_view line = text.substr(0, text.find(L'\n'));
        text.remove_prefix(std::min(line.size() + 1, text.size()));
        std::wstring words(line.substr(0, line.find_last_not_of(kSpace) + 1)); // 0 if there are none
        Block& block = blocks.emplace_back();
        block.paragraph = Paragraph{.end = letters, .after = 4, .lineHeight = {LineHeight::Kind::Times, 1.1f}};
        if (!words.empty())
        {
            block.paragraph->pieces.push_back({.text = std::move(words), .letters = letters});
        }
    }
    constexpr Frame kPage = {0, 0, 595.3f, 841.9f}; // A4
    constexpr float kMargin = 64;
    constexpr Frame kMargins = {kMargin, kMargin, kPage.right - kMargin, kPage.bottom - kMargin};
    auto page = std::make_unique<PrintedPage>(kPage.Width(), kPage.Height());
    Typesetter typesetter;
    Flow flow(typesetter, kPage, kMargins, kMargins.top, kMargins.bottom);
    flow.Put(blocks);
    flow.Draw(*page, 0, 0);
    return page;
}

} // namespace lc
