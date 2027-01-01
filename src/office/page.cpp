#include "pch.h"

#include "office/page.h"

#include <array>
#include <cmath>
#include <numbers>

#include <wincodec.h>

namespace lc
{
namespace
{

D2D1_COLOR_F ToColor(uint32_t color) noexcept
{
    return D2D1::ColorF(color & 0xffffff, static_cast<float>(color >> 24) / 255);
}

D2D1_RECT_F ToRectangle(const Frame& frame) noexcept
{
    return {frame.left, frame.top, frame.right, frame.bottom};
}

wil::com_ptr<ID2D1SolidColorBrush> MakeBrush(ID2D1RenderTarget& target, uint32_t color)
{
    wil::com_ptr<ID2D1SolidColorBrush> brush;
    THROW_IF_FAILED(target.CreateSolidColorBrush(ToColor(color), &brush));
    return brush;
}

wil::com_ptr<ID2D1Factory> FactoryOf(ID2D1RenderTarget& target)
{
    wil::com_ptr<ID2D1Factory> factory;
    target.GetFactory(&factory);
    return factory;
}

wil::com_ptr<ID2D1Geometry> MakeGeometry(ID2D1RenderTarget& target, const Outline& outline)
{
    wil::com_ptr<ID2D1PathGeometry> geometry;
    THROW_IF_FAILED(FactoryOf(target)->CreatePathGeometry(&geometry));
    wil::com_ptr<ID2D1GeometrySink> sink;
    THROW_IF_FAILED(geometry->Open(&sink));
    sink->SetFillMode(outline.isUnion ? D2D1_FILL_MODE_WINDING : D2D1_FILL_MODE_ALTERNATE);
    bool isOpen = false;
    const auto finish = [&](D2D1_FIGURE_END end) {
        if (std::exchange(isOpen, false))
        {
            sink->EndFigure(end);
        }
    };
    size_t next = 0;
    for (const Outline::Step step : outline.steps)
    {
        const D2D1_POINT_2F* const places = &outline.places[next];
        switch (step)
        {
        case Outline::Step::Move:
        case Outline::Step::Trace:
            finish(D2D1_FIGURE_END_OPEN);
            sink->BeginFigure(places[0],
                              step == Outline::Step::Move ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
            isOpen = true;
            ++next;
            break;
        case Outline::Step::Line:
            sink->AddLine(places[0]);
            ++next;
            break;
        case Outline::Step::Curve:
            sink->AddBezier({places[0], places[1], places[2]});
            next += 3;
            break;
        case Outline::Step::Close:
            finish(D2D1_FIGURE_END_CLOSED);
            break;
        }
    }
    finish(D2D1_FIGURE_END_OPEN);
    THROW_IF_FAILED(sink->Close());
    return geometry;
}

// Direct2D wants the colours multiplied by the opacity.
wil::com_ptr<ID2D1Bitmap> MakeBitmap(ID2D1RenderTarget& target, const Picture& picture)
{
    std::vector<uint8_t> pixels = picture.pixels;
    for (size_t i = 0; i < pixels.size(); i += 4)
    {
        const unsigned opacity = picture.hasAlpha ? pixels[i + 3] : 255u;
        for (size_t channel = 0; channel < 3; ++channel)
        {
            pixels[i + channel] = static_cast<uint8_t>((pixels[i + channel] * opacity + 127) / 255);
        }
        pixels[i + 3] = static_cast<uint8_t>(opacity);
    }
    wil::com_ptr<ID2D1Bitmap> bitmap;
    THROW_IF_FAILED(target.CreateBitmap(
        D2D1::SizeU(static_cast<UINT32>(picture.width), static_cast<UINT32>(picture.height)), pixels.data(),
        static_cast<UINT32>(4 * picture.width),
        D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &bitmap));
    return bitmap;
}

wil::com_ptr<ID2D1Brush> MakeBrush(ID2D1RenderTarget& target, const Paint& paint, const Frame& frame)
{
    const D2D1_POINT_2F middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
    if (paint.picture)
    {
        const Picture& picture = *paint.picture;
        const bool isTiled = paint.tile > 0;
        const float x = isTiled ? paint.tile : frame.Width() / static_cast<float>(picture.width);
        const float y = isTiled ? paint.tile : frame.Height() / static_cast<float>(picture.height);
        const auto matrix = D2D1::Matrix3x2F::Scale(x, y) * D2D1::Matrix3x2F::Translation(frame.left, frame.top);
        const auto beside = isTiled ? D2D1_EXTEND_MODE_WRAP : D2D1_EXTEND_MODE_CLAMP;
        wil::com_ptr<ID2D1BitmapBrush> brush;
        THROW_IF_FAILED(target.CreateBitmapBrush(MakeBitmap(target, picture).get(),
                                                 D2D1::BitmapBrushProperties(beside, beside),
                                                 D2D1::BrushProperties(1, matrix), &brush));
        return brush;
    }
    if (paint.stops.empty())
    {
        return MakeBrush(target, paint.color);
    }
    std::vector<D2D1_GRADIENT_STOP> stops;
    std::ranges::transform(paint.stops, std::back_inserter(stops),
                           [](const Paint::Stop& stop) { return D2D1_GRADIENT_STOP{stop.place, ToColor(stop.color)}; });
    wil::com_ptr<ID2D1GradientStopCollection> collection;
    THROW_IF_FAILED(target.CreateGradientStopCollection(stops.data(), static_cast<UINT32>(stops.size()), &collection));
    if (paint.isRound)
    {
        wil::com_ptr<ID2D1RadialGradientBrush> brush;
        THROW_IF_FAILED(target.CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(middle, {}, frame.Width() * 0.71f, frame.Height() * 0.71f),
            collection.get(), &brush));
        return brush;
    }
    // As far as the corners are away in this direction
    const float angle = paint.angle * 3.14159265f / 180;
    const float x = std::cos(angle);
    const float y = std::sin(angle);
    const float length = (std::abs(x) * frame.Width() + std::abs(y) * frame.Height()) / 2;
    wil::com_ptr<ID2D1LinearGradientBrush> brush;
    THROW_IF_FAILED(target.CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties({middle.x - x * length, middle.y - y * length},
                                            {middle.x + x * length, middle.y + y * length}),
        collection.get(), &brush));
    return brush;
}

wil::com_ptr<ID2D1StrokeStyle> MakeStyle(ID2D1RenderTarget& target, const Pen& pen)
{
    wil::com_ptr<ID2D1StrokeStyle> style;
    if (pen.dashes != Pen::Dashes::None || pen.isRound)
    {
        const auto kind = pen.dashes == Pen::Dashes::Dots     ? D2D1_DASH_STYLE_DOT
                          : pen.dashes == Pen::Dashes::Dashes ? D2D1_DASH_STYLE_DASH
                                                              : D2D1_DASH_STYLE_SOLID;
        const auto cap = pen.isRound ? D2D1_CAP_STYLE_ROUND : D2D1_CAP_STYLE_FLAT;
        const auto corner = pen.isRound ? D2D1_LINE_JOIN_ROUND : D2D1_LINE_JOIN_MITER;
        THROW_IF_FAILED(FactoryOf(target)->CreateStrokeStyle(
            D2D1::StrokeStyleProperties(cap, cap, D2D1_CAP_STYLE_FLAT, corner, 10, kind), nullptr, 0, &style));
    }
    return style;
}

Frame FrameOf(const Outline& outline) noexcept
{
    const auto [left, right] = std::ranges::minmax(outline.places, {}, &D2D1_POINT_2F::x);
    const auto [top, bottom] = std::ranges::minmax(outline.places, {}, &D2D1_POINT_2F::y);
    return {left.x, top.y, right.x, bottom.y};
}

} // namespace

D2D1::Matrix3x2F Rotation(float degrees, D2D1_POINT_2F middle) noexcept
{
    const double angle = degrees * std::numbers::pi / 180;
    const auto right = static_cast<float>(std::cos(angle));
    const auto down = static_cast<float>(std::sin(angle));
    const float x = middle.x - middle.x * right + middle.y * down;
    const float y = middle.y - middle.x * down - middle.y * right;
    return {right, down, -down, right, x, y};
}

void Outline::MoveTo(float x, float y)
{
    steps.push_back(Step::Move);
    places.push_back({x, y});
}

void Outline::TraceFrom(float x, float y)
{
    steps.push_back(Step::Trace);
    places.push_back({x, y});
}

void Outline::LineTo(float x, float y)
{
    if (steps.empty() || steps.back() == Step::Close)
    {
        MoveTo(x, y);
        return;
    }
    steps.push_back(Step::Line);
    places.push_back({x, y});
}

void Outline::CurveTo(D2D1_POINT_2F first, D2D1_POINT_2F second, D2D1_POINT_2F end)
{
    if (steps.empty() || steps.back() == Step::Close)
    {
        MoveTo(first.x, first.y);
    }
    steps.push_back(Step::Curve);
    places.insert(places.end(), {first, second, end});
}

void Outline::CurveTo(D2D1_POINT_2F middle, D2D1_POINT_2F end)
{
    const D2D1_POINT_2F from = places.empty() ? middle : places.back();
    const auto between = [&](D2D1_POINT_2F point) {
        return D2D1_POINT_2F{point.x + (middle.x - point.x) * 2 / 3, point.y + (middle.y - point.y) * 2 / 3};
    };
    CurveTo(between(from), between(end), end);
}

void Outline::Close()
{
    if (!steps.empty() && steps.back() != Step::Close)
    {
        steps.push_back(Step::Close);
    }
}

Outline Outline::Around(const Frame& frame)
{
    Outline outline;
    outline.MoveTo(frame.left, frame.top);
    outline.LineTo(frame.right, frame.top);
    outline.LineTo(frame.right, frame.bottom);
    outline.LineTo(frame.left, frame.bottom);
    outline.Close();
    return outline;
}

PrintedPage::PrintedPage(float width, float height, uint32_t paper) : m_paper(paper)
{
    SetSize(width, height);
}

void PrintedPage::SetSize(float width, float height)
{
    constexpr float kLongest = 14400; // 200 inches, which is more than any program allows
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !(width >= 1 && height >= 1 && width <= kLongest && height <= kLongest));
    // It consists of shapes instead of pixels, so there is no size that has to be kept.
    constexpr float kSmallest = 2048;
    constexpr float kLargest = 4096;
    const float longer = std::max(width, height);
    const float scale = std::clamp(2 * longer, kSmallest, kLargest) / longer;
    m_width = width;
    m_height = height;
    m_pixelWidth = std::max(1, static_cast<int>(std::lround(width * scale)));
    m_pixelHeight = std::max(1, static_cast<int>(std::lround(height * scale)));
}

void PrintedPage::CropTo(const Frame& frame)
{
    SetSize(frame.Width(), frame.Height());
    m_left = frame.left;
    m_top = frame.top;
}

void PrintedPage::Add(const Frame& frame, std::function<void(ID2D1RenderTarget& target)> draw)
{
    constexpr size_t kMostThings = 200'000; // Nobody could see more than that.
    if (m_things.size() < kMostThings)
    {
        m_things.push_back({m_matrix, m_window, std::move(draw)});
    }
    const auto& matrix = *D2D1::Matrix3x2F::ReinterpretBaseType(&m_matrix);
    for (const D2D1_POINT_2F corner :
         {D2D1_POINT_2F{frame.left, frame.top}, D2D1_POINT_2F{frame.right, frame.top},
          D2D1_POINT_2F{frame.right, frame.bottom}, D2D1_POINT_2F{frame.left, frame.bottom}})
    {
        const D2D1_POINT_2F place = matrix.TransformPoint(corner);
        const Frame before = m_used.value_or(Frame{place.x, place.y, place.x, place.y});
        m_used = {std::min(before.left, place.x), std::min(before.top, place.y), std::max(before.right, place.x),
                  std::max(before.bottom, place.y)};
    }
}

void PrintedPage::Fill(const Frame& frame, uint32_t color)
{
    if (color >> 24 != 0)
    {
        Add(frame, [=](ID2D1RenderTarget& target) {
            // With soft edges, there would be a thin line between two of them. Very thin ones need these edges.
            D2D1_MATRIX_3X2_F matrix{};
            target.GetTransform(&matrix);
            constexpr float kThin = 2;
            const bool isStraight = matrix._12 == 0 && matrix._21 == 0;
            const bool isThick =
                std::min(std::abs(matrix._11) * frame.Width(), std::abs(matrix._22) * frame.Height()) > kThin;
            target.SetAntialiasMode(isStraight && isThick ? D2D1_ANTIALIAS_MODE_ALIASED
                                                          : D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            target.FillRectangle(ToRectangle(frame), MakeBrush(target, color).get());
            target.SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        });
    }
}

void PrintedPage::Fill(Outline outline, Paint paint, const Frame& frame)
{
    if (!paint.IsNothing() && !outline.steps.empty())
    {
        const Frame around = FrameOf(outline);
        Add(around, [=, outline = std::move(outline), paint = std::move(paint)](ID2D1RenderTarget& target) {
            target.FillGeometry(MakeGeometry(target, outline).get(), MakeBrush(target, paint, frame).get());
        });
    }
}

void PrintedPage::DrawArrow(D2D1_POINT_2F tip, D2D1_POINT_2F from, const Pen& pen)
{
    const float x = tip.x - from.x;
    const float y = tip.y - from.y;
    const float distance = std::hypot(x, y);
    if (!(distance > 0))
    {
        return;
    }
    const float length = std::max(3 * pen.width, 4.5f) / distance;
    const D2D1_POINT_2F back = {tip.x - x * length, tip.y - y * length};
    Outline arrow;
    arrow.MoveTo(tip.x, tip.y);
    arrow.LineTo(back.x - y * length / 2, back.y + x * length / 2);
    arrow.LineTo(back.x + y * length / 2, back.y - x * length / 2);
    arrow.Close();
    Fill(std::move(arrow), Paint{.color = pen.color}, {});
}

// Direct2D cuts a line into all of its dashes, also into those that are beside the paper. In a damaged file, a line can
// be so long that this never ends.
Pen PrintedPage::WithoutTooManyDashes(Pen pen, std::span<const D2D1_POINT_2F> places) noexcept
{
    constexpr float kMost = 1'000'000;
    float length = 0;
    for (size_t i = 1; i < places.size() && pen.dashes != Pen::Dashes::None; ++i)
    {
        length += std::hypot(places[i].x - places[i - 1].x, places[i].y - places[i - 1].y) / pen.width;
    }
    const bool isPossible = m_dashed + length < kMost;
    m_dashed += isPossible ? length : 0;
    pen.dashes = isPossible ? pen.dashes : Pen::Dashes::None;
    return pen;
}

void PrintedPage::Draw(Outline outline, const Pen& pen)
{
    if (!pen.IsNothing() && !outline.steps.empty())
    {
        const std::vector<D2D1_POINT_2F>& places = outline.places;
        if (pen.hasFirstArrow && places.size() > 1)
        {
            DrawArrow(places[0], places[1], pen);
        }
        if (pen.hasLastArrow && places.size() > 1)
        {
            DrawArrow(places.back(), places[places.size() - 2], pen);
        }
        const Frame around = FrameOf(outline);
        const Pen possible = WithoutTooManyDashes(pen, places);
        Add(around, [pen = possible, outline = std::move(outline)](ID2D1RenderTarget& target) {
            target.DrawGeometry(MakeGeometry(target, outline).get(), MakeBrush(target, pen.color).get(), pen.width,
                                MakeStyle(target, pen).get());
        });
    }
}

void PrintedPage::DrawLine(D2D1_POINT_2F from, D2D1_POINT_2F to, const Pen& pen)
{
    if (!pen.IsNothing())
    {
        const Frame around = {from.x, from.y, to.x, to.y};
        const std::array places = {from, to};
        Add(around, [=, pen = WithoutTooManyDashes(pen, places)](ID2D1RenderTarget& target) {
            target.DrawLine(from, to, MakeBrush(target, pen.color).get(), pen.width, MakeStyle(target, pen).get());
        });
    }
}

void PrintedPage::DrawLetters(wil::com_ptr<IDWriteTextLayout> letters, D2D1_POINT_2F place, uint32_t color)
{
    DWRITE_TEXT_METRICS size{};
    letters->GetMetrics(&size);
    const Frame around = {place.x + size.left, place.y + size.top, place.x + size.left + size.width,
                          place.y + size.top + size.height};
    Add(around, [=, letters = std::move(letters)](ID2D1RenderTarget& target) {
        constexpr auto kOptions = D2D1_DRAW_TEXT_OPTIONS_NO_SNAP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT;
        target.DrawTextLayout(place, letters.get(), MakeBrush(target, color).get(), kOptions);
    });
}

void PrintedPage::DrawPicture(std::shared_ptr<const Picture> picture, const Frame& frame, const Frame& part,
                              float opacity)
{
    if (!picture || picture->pixels.empty() || !(frame.Width() > 0 && frame.Height() > 0))
    {
        return;
    }
    Add(frame, [=, picture = std::move(picture)](ID2D1RenderTarget& target) {
        const auto width = static_cast<float>(picture->width);
        const auto height = static_cast<float>(picture->height);
        const D2D1_RECT_F source = {part.left * width, part.top * height, part.right * width, part.bottom * height};
        target.DrawBitmap(MakeBitmap(target, *picture).get(), ToRectangle(frame), opacity,
                          D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, source);
    });
}

Picture PrintedPage::Decode(int maxSize)
{
    const int longer = std::max(m_pixelWidth, m_pixelHeight);
    const bool isSmaller = maxSize > 0 && maxSize < longer;
    const float share = isSmaller ? static_cast<float>(maxSize) / static_cast<float>(longer) : 1;
    // Very small letters look better when they were larger before.
    constexpr int kReadable = 1024;
    const int finer = isSmaller ? std::max(1, kReadable / maxSize) : 1;
    const auto toPixels = [&](int length) {
        return finer * std::max(1, static_cast<int>(std::lround(static_cast<float>(length) * share)));
    };
    const int width = toPixels(m_pixelWidth);
    const int height = toPixels(m_pixelHeight);

    const auto imaging = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    wil::com_ptr<IWICBitmap> bitmap;
    THROW_IF_FAILED(imaging->CreateBitmap(static_cast<UINT>(width), static_cast<UINT>(height),
                                          GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap));
    wil::com_ptr<ID2D1Factory> factory;
    THROW_IF_FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.put()));
    wil::com_ptr<ID2D1RenderTarget> target;
    THROW_IF_FAILED(factory->CreateWicBitmapRenderTarget(
        bitmap.get(),
        D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                     D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96,
                                     96),
        &target));

    // Without this, letters move to the next pixel, and the smallest ones have no soft edges.
    wil::com_ptr<IDWriteFactory> letters;
    THROW_IF_FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                        reinterpret_cast<IUnknown**>(letters.put())));
    wil::com_ptr<IDWriteRenderingParams> look;
    THROW_IF_FAILED(letters->CreateCustomRenderingParams(1.8f, 0.5f, 0, DWRITE_PIXEL_GEOMETRY_FLAT,
                                                         DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, &look));
    target->SetTextRenderingParams(look.get());
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    const auto scale =
        D2D1::Matrix3x2F::Translation(-m_left, -m_top) *
        D2D1::Matrix3x2F::Scale(static_cast<float>(width) / m_width, static_cast<float>(height) / m_height);
    target->BeginDraw();
    target->Clear(ToColor(m_paper | 0xff000000));
    for (const Thing& thing : m_things)
    {
        target->SetTransform(*D2D1::Matrix3x2F::ReinterpretBaseType(&thing.matrix) * scale);
        if (thing.window)
        {
            target->PushAxisAlignedClip(ToRectangle(*thing.window), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        }
        thing.draw(*target);
        if (thing.window)
        {
            target->PopAxisAlignedClip();
        }
    }
    THROW_IF_FAILED(target->EndDraw());

    Picture picture{.width = width, .height = height};
    picture.pixels.resize(size_t{4} * width * height);
    THROW_IF_FAILED(bitmap->CopyPixels(nullptr, static_cast<UINT>(4 * width), static_cast<UINT>(picture.pixels.size()),
                                       picture.pixels.data()));
    return Shrink(picture, finer);
}

} // namespace lc
