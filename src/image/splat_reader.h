#pragma once

// Draws scans that look like photos from every side. Explorer shows that.

#include "image/picture_reader.h"
#include "image/splat_file.h"

namespace lc
{

class SplatReader final : public PictureReader
{
public:
    // Throws when there is nothing to see.
    explicit SplatReader(Splats scan);

    int Width() const noexcept override { return kSize; }
    int Height() const noexcept override { return kSize; }
    bool HasAlpha() const noexcept override { return true; }
    Picture Decode(int maxSize = 0) override;

private:
    class Canvas;
    static constexpr int kSize = 1024;
    using Point = std::array<float, 3>;

    void FindMiddle();

    Splats m_scan;
    Point m_middle{};
    float m_radius = 0; // What is farther away is left out.
};

} // namespace lc
