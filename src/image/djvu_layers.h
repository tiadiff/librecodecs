#pragma once

// The two layers of a scanned page in a DjVu file: the ink, which is sharp and mostly consists of letters, and what is
// below it, such as photos and the colour of the paper.

#include "image/djvu_bits.h"
#include "image/picture.h"

#include <functional>
#include <memory>

namespace lc
{

// A piece of ink. There is one byte for every pixel, 1 where it is black, and rows go from top to bottom.
struct InkShape
{
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;

    bool IsBlack(int x, int y) const noexcept
    {
        return x >= 0 && x < width && y >= 0 && y < height &&
               pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] != 0;
    }
};

using InkShapes = std::vector<std::shared_ptr<const InkShape>>;

// The letters that several pages have in common. They can be based on others.
InkShapes ReadCommonShapes(std::span<const uint8_t> data, const InkShapes& common);

// Gives away all pieces of a page in their order, with the place of their upper left corner. Of a damaged page, what
// comes before the damage.
using PlaceInk = std::function<void(const InkShape& shape, int left, int top)>;
void ReadInk(std::span<const uint8_t> data, const InkShapes& common, const PlaceInk& place);

// A photo in several pieces, each of which makes it more exact.
class ScannedPhoto
{
public:
    ScannedPhoto();
    ~ScannedPhoto();
    ScannedPhoto(ScannedPhoto&&) noexcept;
    ScannedPhoto& operator=(ScannedPhoto&&) noexcept;

    void Add(std::span<const uint8_t> piece);

    bool IsEmpty() const noexcept { return m_channels.empty(); }
    // At least as wide as this, if it is not smaller itself
    Picture Finish(int width) const;

private:
    class Channel;

    int m_width = 0;
    int m_height = 0;
    int m_delay = 0; // The colours begin later than the brightness.
    std::vector<Channel> m_channels;
};

} // namespace lc
