#pragma once

// Puts pictures on top of each other: the icon of an app for phones consists of two, and a game of children of many.

#include "image/picture_reader.h"

namespace lc
{

class Collage final : public PictureReader
{
public:
    // Where a pixel of a picture goes: x' = xx * x + xy * y + left and y' = yx * x + yy * y + top
    struct Placement
    {
        float xx = 1;
        float xy = 0;
        float yx = 0;
        float yy = 1;
        float left = 0;
        float top = 0;
    };

    // It is transparent at first.
    Collage(int width, int height);

    int Width() const noexcept override { return m_picture.width; }
    int Height() const noexcept override { return m_picture.height; }
    bool HasAlpha() const noexcept override { return true; }
    Picture Decode(int maxSize = 0) override;

    void Fill(uint32_t color) noexcept; // written like 0xaarrggbb
    void Add(const Picture& picture, const Placement& placement, float opacity = 1);
    // As large as everything
    void Add(const Picture& picture);
    // Cuts the corners off, in shares of the width.
    void Round(float radius) noexcept;

private:
    void Cover(size_t pixel, const std::array<float, 4>& color) noexcept;

    Picture m_picture;
};

// The first ones of several pictures, in as many rows as there are in each. If there is only one, it stays as it is.
std::unique_ptr<Collage> ShowTogether(const std::vector<Picture>& pictures, size_t most, uint32_t paper = 0);

} // namespace lc
