#pragma once

// Draws text with the fonts of Windows. Only its shape comes out of that, so whoever uses it can choose the colours,
// and change them later.

struct IDWriteFactory2;
struct IDWriteTextLayout;

namespace lc
{

struct TextShape
{
    // A piece of the text. If it goes on in the next row, there is another one for that.
    struct Part
    {
        size_t piece = 0;
        int row = 0;
        float left = 0;
        float right = 0;
        bool isReversed = false; // read from the right to the left
    };

    int width = 0;
    int rowHeight = 0;
    int rows = 0;
    std::vector<uint8_t> opacity; // of every pixel
    std::vector<Part> parts;

    int Height() const noexcept { return rows * rowHeight; }
};

class TextPainter
{
public:
    TextPainter();
    ~TextPainter();

    // How wide a text is in a single row.
    float Measure(std::wstring_view text, float size) const;

    // Puts it in the middle of the width, in several rows if it is too long for one. The pieces have these lengths and
    // follow each other.
    TextShape Draw(std::wstring_view text, float size, int width, std::span<const size_t> pieces = {}) const;

private:
    wil::com_ptr<IDWriteTextLayout> Arrange(std::wstring_view text, float size, float width) const;

    wil::com_ptr<IDWriteFactory2> m_factory;
};

} // namespace lc
