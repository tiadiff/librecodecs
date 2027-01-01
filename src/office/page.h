#pragma once

// What is printed on paper: letters, lines, areas and pictures. All lengths are points, and an inch has 72 of them.

#include "image/picture_reader.h"

#include <functional>
#include <span>
#include <string>

#include <d2d1_1.h>
#include <dwrite_2.h>

namespace lc
{

struct Frame
{
    float left = 0;
    float top = 0;
    float right = 0;
    float bottom = 0;

    float Width() const noexcept { return right - left; }
    float Height() const noexcept { return bottom - top; }
    Frame Moved(float x, float y) const noexcept { return {left + x, top + y, right + x, bottom + y}; }
};

// The outline of something, as a list of what a pen does
struct Outline
{
    enum class Step : uint8_t
    {
        Move,
        Trace, // the same, but what follows does not belong to the area
        Line,
        Curve, // with two places that attract it, and the end
        Close,
    };
    std::vector<Step> steps;
    std::vector<D2D1_POINT_2F> places;
    bool isUnion =
        false; // Where two of its areas are, there is no hole. All of them have to go around in one direction.

    void MoveTo(float x, float y);
    void TraceFrom(float x, float y);
    void LineTo(float x, float y);
    void CurveTo(D2D1_POINT_2F first, D2D1_POINT_2F second, D2D1_POINT_2F end);
    void CurveTo(D2D1_POINT_2F middle, D2D1_POINT_2F end); // with only one place that attracts it
    void Close();
    static Outline Around(const Frame& frame);
};

// With what an area is filled. Colours are written like 0xaarrggbb.
struct Paint
{
    struct Stop
    {
        float place = 0; // from 0 to 1
        uint32_t color = 0;
    };
    uint32_t color = 0;
    std::vector<Stop> stops; // if one colour becomes another one
    float angle = 0;         // of the way from the first to the last, in degrees
    bool isRound = false;    // from the middle to the edges
    std::shared_ptr<const Picture> picture;
    float tile = 0; // how large one of its pixels is, if it is repeated. Otherwise, it covers everything.

    bool IsNothing() const noexcept { return color >> 24 == 0 && stops.empty() && !picture; }
};

struct Pen
{
    enum class Dashes : uint8_t
    {
        None,
        Dots,
        Dashes,
    };
    uint32_t color = 0;
    float width = 0;
    Dashes dashes = Dashes::None;
    bool hasFirstArrow = false; // at the beginning of what it draws
    bool hasLastArrow = false;
    bool isRound = false; // at its ends and corners

    bool IsNothing() const noexcept { return color >> 24 == 0 || !(width > 0); }
};

// Turns something around a point, by degrees to the right. The one of Direct2D crashes in 32-bit programs on some
// versions of Windows.
D2D1::Matrix3x2F Rotation(float degrees, D2D1_POINT_2F middle = {}) noexcept;

class PrintedPage final : public PictureReader
{
public:
    using Matrix = D2D1_MATRIX_3X2_F;

    PrintedPage(float width, float height, uint32_t paper = 0xffffffff);

    int Width() const noexcept override { return m_pixelWidth; }
    int Height() const noexcept override { return m_pixelHeight; }
    bool HasAlpha() const noexcept override { return false; }
    Picture Decode(int maxSize = 0) override;

    // Everything is above what was there before. The matrix and the window count for what comes after them.
    void Turn(const Matrix& matrix) noexcept { m_matrix = matrix; }
    const Matrix& Turned() const noexcept { return m_matrix; }
    void LookThrough(const std::optional<Frame>& window) noexcept { m_window = window; }

    void Fill(const Frame& frame, uint32_t color);
    void Fill(Outline outline, Paint paint, const Frame& frame);
    void Draw(Outline outline, const Pen& pen);
    void DrawLine(D2D1_POINT_2F from, D2D1_POINT_2F to, const Pen& pen);
    // The place is the corner at the top and the left.
    void DrawLetters(wil::com_ptr<IDWriteTextLayout> letters, D2D1_POINT_2F place, uint32_t color);
    // Of the picture, only a part may be wanted, in shares of its size.
    void DrawPicture(std::shared_ptr<const Picture> picture, const Frame& frame, const Frame& part = {0, 0, 1, 1},
                     float opacity = 1);

    bool IsEmpty() const noexcept { return m_things.empty(); }
    // The part on which there is something, even if some of it is beside the paper. Shadows and wide lines go a bit
    // farther.
    const std::optional<Frame>& Used() const noexcept { return m_used; }
    // Only this part is shown.
    void CropTo(const Frame& frame);

private:
    struct Thing
    {
        Matrix matrix;
        std::optional<Frame> window;
        std::function<void(ID2D1RenderTarget& target)> draw;
    };

    void Add(const Frame& frame, std::function<void(ID2D1RenderTarget& target)> draw);
    Pen WithoutTooManyDashes(Pen pen, std::span<const D2D1_POINT_2F> places) noexcept;
    void SetSize(float width, float height);
    void DrawArrow(D2D1_POINT_2F tip, D2D1_POINT_2F from, const Pen& pen);

    float m_width = 0;
    float m_height = 0;
    float m_left = 0; // where it begins, if it is cropped
    float m_top = 0;
    int m_pixelWidth = 0;
    int m_pixelHeight = 0;
    uint32_t m_paper;
    Matrix m_matrix = D2D1::Matrix3x2F::Identity();
    std::optional<Frame> m_window;
    std::optional<Frame> m_used;
    std::vector<Thing> m_things;
    float m_dashed = 0; // how long all lines with dashes are, measured with their own width
};

} // namespace lc
