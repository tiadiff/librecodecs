#include "pch.h"

#include "support/printed_page.h"
#include "image/previews.h"
#include "support/made_files.h"

namespace lctest
{

Page::Page(const std::string& file, float width)
{
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()));
    THROW_HR_IF_NULL(E_FAIL, reader);
    m_picture = reader->Decode();
    m_scale = static_cast<float>(m_picture.width) / width;
}

uint32_t Page::At(float x, float y) const
{
    const int column = std::clamp(static_cast<int>(x * m_scale), 0, m_picture.width - 1);
    const int row = std::clamp(static_cast<int>(y * m_scale), 0, m_picture.height - 1);
    const uint8_t* const pixel = &m_picture.pixels[size_t{4} * (size_t{1} * row * m_picture.width + column)];
    uint32_t color = 0;
    for (int channel = 2; channel >= 0; --channel)
    {
        color = color << 8 | static_cast<uint32_t>((pixel[channel] + 8) / 17 * 17);
    }
    return color;
}

bool Page::Has(uint32_t color, float left, float top, float right, float bottom) const
{
    for (float y = top; y < bottom; y += 0.5f)
    {
        for (float x = left; x < right; x += 0.5f)
        {
            if (At(x, y) == color)
            {
                return true;
            }
        }
    }
    return false;
}

bool LookTheSame(const std::string& one, const std::string& other, const wchar_t* name)
{
    const auto draw = [&](const std::string& file) {
        const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()), name);
        THROW_HR_IF_NULL(E_FAIL, reader);
        constexpr int kSize = 800;
        return reader->Decode(kSize).pixels;
    };
    constexpr int kTries = 3;
    for (int i = 0; i < kTries; ++i)
    {
        if (draw(one) == draw(other))
        {
            return true;
        }
    }
    return false;
}

} // namespace lctest
