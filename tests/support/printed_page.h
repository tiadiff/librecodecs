#pragma once

// The first page of a document, whose pixels tell whether everything is at the right place. All lengths are points.

#include "image/picture_reader.h"

#include <string>

namespace lctest
{

constexpr uint32_t kRed = 0xff0000;
constexpr uint32_t kGreen = 0x00ff00;
constexpr uint32_t kBlue = 0x0000ff;
constexpr uint32_t kYellow = 0xffff00;
constexpr uint32_t kWhite = 0xffffff;

class Page
{
public:
    // How wide it is has to be known, because the picture may have any size.
    Page(const std::string& file, float width);

    float Height() const { return static_cast<float>(m_picture.height) / m_scale; }

    // Rounded to colours that are easy to write
    uint32_t At(float x, float y) const;
    // Whether anything has this colour between two places
    bool Has(uint32_t color, float left, float top, float right, float bottom) const;

private:
    lc::Picture m_picture;
    float m_scale = 1;
};

// Whether two files have the same thumbnail. The fonts of a computer can change at any moment, for example when another
// program brings its own. So both are drawn again before the answer is no.
bool LookTheSame(const std::string& one, const std::string& other, const wchar_t* name = nullptr);

} // namespace lctest
