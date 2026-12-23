#pragma once

// Turns decoded pictures into bitmaps for the imaging components and the shell.

#include "common/ffmpeg.h"

namespace lc
{

// An upright picture: blue, green, red and alpha with 8 bits each, rows from top to bottom.
struct Picture
{
    int width = 0;
    int height = 0;
    bool hasAlpha = false;
    std::vector<uint8_t> pixels; // rows of 4 * width bytes
};

// How a stored picture has to be turned and mirrored for display, as the matrix that maps its coordinates:
// x' = xx * x + xy * y and y' = yx * x + yy * y. All elements are -1, 0 or 1.
struct Orientation
{
    int xx = 1;
    int xy = 0;
    int yx = 0;
    int yy = 1;

    // From the matrix FFmpeg uses; angles that are not quarter turns are rounded.
    static Orientation FromDisplayMatrix(std::span<const int32_t> matrix) noexcept;
    // From MF_MT_VIDEO_ROTATION.
    static Orientation FromVideoRotation(uint32_t degrees) noexcept;

    bool SwapsSides() const noexcept { return xy != 0; }
};

struct RenderOptions
{
    Orientation orientation;
    const AVFrame* alpha = nullptr; // a picture whose brightness is the opacity
    AVRational pixelAspect{1, 1};
    int maxSize = 0;           // shrink the longer side to this length; 0 keeps the size
    bool isStillImage = false; // decides what unspecified colours mean
    bool hasProfile = false;   // the colours are described by a profile that goes along with the picture
};

Picture RenderPicture(const AVFrame& frame, const RenderOptions& options);

} // namespace lc
