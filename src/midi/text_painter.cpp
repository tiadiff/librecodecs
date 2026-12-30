#include "pch.h"

#include "midi/text_painter.h"

#include <cmath>

#include <dwrite_2.h>

namespace lc
{
namespace
{

using namespace Microsoft::WRL;

// Receives the letters of a text with their places.
class LetterDrawer final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IDWriteTextRenderer, IDWritePixelSnapping>>
{
public:
    LetterDrawer(IDWriteFactory2* factory, TextShape& shape) : m_factory(factory), m_shape(shape) {}

    IFACEMETHODIMP IsPixelSnappingDisabled(void*, BOOL* isDisabled) noexcept override
    {
        *isDisabled = TRUE;
        return S_OK;
    }

    IFACEMETHODIMP GetCurrentTransform(void*, DWRITE_MATRIX* transform) noexcept override
    {
        *transform = {.m11 = 1, .m22 = 1};
        return S_OK;
    }

    IFACEMETHODIMP GetPixelsPerDip(void*, FLOAT* pixels) noexcept override
    {
        *pixels = 1;
        return S_OK;
    }

    IFACEMETHODIMP DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN* letters,
                                const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) noexcept override
    try
    {
        constexpr DWRITE_TEXTURE_TYPE kKind = DWRITE_TEXTURE_ALIASED_1x1; // it is called that, but has soft edges
        wil::com_ptr<IDWriteGlyphRunAnalysis> analysis;
        THROW_IF_FAILED(m_factory->CreateGlyphRunAnalysis(letters, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
                                                          mode, DWRITE_GRID_FIT_MODE_DISABLED,
                                                          DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, x, y, &analysis));
        RECT area{};
        THROW_IF_FAILED(analysis->GetAlphaTextureBounds(kKind, &area));
        const RECT whole{0, 0, m_shape.width, m_shape.Height()};
        RECT visible{};
        if (!IntersectRect(&visible, &area, &whole))
        {
            return S_OK; // spaces, for example
        }
        const ptrdiff_t width = ptrdiff_t{area.right} - area.left;
        std::vector<uint8_t> opacity(static_cast<size_t>(width * (ptrdiff_t{area.bottom} - area.top)));
        THROW_IF_FAILED(
            analysis->CreateAlphaTexture(kKind, &area, opacity.data(), static_cast<UINT32>(opacity.size())));
        for (LONG row = visible.top; row < visible.bottom; ++row)
        {
            const uint8_t* source = opacity.data() + width * (row - area.top) + (visible.left - area.left);
            uint8_t* target = m_shape.opacity.data() + ptrdiff_t{m_shape.width} * row + visible.left;
            for (LONG column = visible.left; column < visible.right; ++column, ++source, ++target)
            {
                *target = std::max(*target, *source);
            }
        }
        return S_OK;
    }
    CATCH_RETURN();

    IFACEMETHODIMP DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) noexcept override
    {
        return S_OK;
    }

    IFACEMETHODIMP DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) noexcept override
    {
        return S_OK;
    }

    IFACEMETHODIMP DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) noexcept override
    {
        return S_OK;
    }

private:
    IDWriteFactory2* const m_factory;
    TextShape& m_shape;
};

// The first letter decides.
bool IsReadFromTheRight(std::wstring_view text)
{
    std::vector<WORD> directions(text.size());
    if (!GetStringTypeW(CT_CTYPE2, text.data(), static_cast<int>(text.size()), directions.data()))
    {
        return false;
    }
    const auto first = std::ranges::find_if(
        directions, [](WORD direction) { return direction == C2_LEFTTORIGHT || direction == C2_RIGHTTOLEFT; });
    return first != directions.end() && *first == C2_RIGHTTOLEFT;
}

float RowHeight(float size) noexcept
{
    return std::ceil(1.36f * size);
}

} // namespace

TextPainter::TextPainter()
{
    THROW_IF_FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2),
                                        reinterpret_cast<IUnknown**>(m_factory.put())));
}

TextPainter::~TextPainter() = default;

wil::com_ptr<IDWriteTextLayout> TextPainter::Arrange(std::wstring_view text, float size, float width) const
{
    constexpr float kHigh = 100'000;
    constexpr float kAscent = 1.08f; // of this font
    wil::com_ptr<IDWriteTextFormat> format;
    THROW_IF_FAILED(m_factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"",
                                                &format));
    THROW_IF_FAILED(format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
    THROW_IF_FAILED(format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, RowHeight(size), kAscent * size));
    if (IsReadFromTheRight(text))
    {
        THROW_IF_FAILED(format->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT));
    }
    wil::com_ptr<IDWriteTextLayout> layout;
    THROW_IF_FAILED(m_factory->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format.get(), width,
                                                kHigh, &layout));
    return layout;
}

float TextPainter::Measure(std::wstring_view text, float size) const
{
    constexpr float kWide = 1'000'000;
    DWRITE_TEXT_METRICS metrics{};
    THROW_IF_FAILED(Arrange(text, size, kWide)->GetMetrics(&metrics));
    return metrics.width;
}

TextShape TextPainter::Draw(std::wstring_view text, float size, int width, std::span<const size_t> pieces) const
{
    constexpr UINT32 kMostRows = 8;
    const wil::com_ptr<IDWriteTextLayout> layout = Arrange(text, size, static_cast<float>(width));
    DWRITE_TEXT_METRICS metrics{};
    THROW_IF_FAILED(layout->GetMetrics(&metrics));
    TextShape shape{
        .width = width,
        .rowHeight = static_cast<int>(RowHeight(size)),
        .rows = static_cast<int>(std::min<UINT32>(metrics.lineCount, kMostRows)),
    };
    shape.opacity.resize(static_cast<size_t>(shape.width) * shape.Height());
    const ComPtr<LetterDrawer> drawer = Make<LetterDrawer>(m_factory.get(), shape);
    THROW_IF_NULL_ALLOC(drawer);
    THROW_IF_FAILED(layout->Draw(nullptr, drawer.Get(), 0, 0));

    std::vector<DWRITE_HIT_TEST_METRICS> places(metrics.lineCount * (metrics.maxBidiReorderingDepth + 1));
    UINT32 begin = 0;
    for (size_t piece = 0; piece < pieces.size(); ++piece)
    {
        const auto length = static_cast<UINT32>(pieces[piece]);
        UINT32 count = 0;
        THROW_IF_FAILED(
            layout->HitTestTextRange(begin, length, 0, 0, places.data(), static_cast<UINT32>(places.size()), &count));
        for (const DWRITE_HIT_TEST_METRICS& place : std::span(places).first(count))
        {
            shape.parts.push_back({
                .piece = piece,
                .row = static_cast<int>(std::lround(place.top / static_cast<float>(shape.rowHeight))),
                .left = place.left,
                .right = place.left + place.width,
                .isReversed = (place.bidiLevel & 1) != 0,
            });
        }
        begin += length;
    }
    return shape;
}

} // namespace lc
