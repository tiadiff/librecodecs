#pragma once

// Turns decoded pictures into bitmaps for the imaging components and the shell.

#include "common/ffmpeg.h"

#include <functional>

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
    // From MF_MT_VIDEO_ROTATION: a quarter turn clockwise for every 90 degrees.
    static Orientation FromVideoRotation(uint32_t degrees) noexcept;

    // This one, and then another.
    Orientation Then(const Orientation& next) const noexcept;

    bool SwapsSides() const noexcept { return xy != 0; }
    bool operator==(const Orientation&) const = default;
};

struct RenderOptions
{
    Orientation orientation;
    const AVFrame* alpha = nullptr; // a picture of the same size, whose brightness is the opacity
    bool isPremultiplied = false;   // the colours are stored multiplied by it
    AVRational pixelAspect{1, 1};
    int maxSize = 0;           // shrink the longer side to this length; 0 keeps the size
    int width = 0;             // make it exactly as large as this, before turning; 0 means as it is
    int height = 0;            //
    bool isStillImage = false; // decides what unspecified colours mean
    bool hasProfile = false;   // the colours are described by a profile that goes along with the picture
};

Picture RenderPicture(const AVFrame& frame, const RenderOptions& options);

// FFmpeg has formats of its own for what comes from JPEG files. They are the same as others, except that they say
// something about the range, and are not liked any more.
void UseCommonFormat(AVFrame& frame) noexcept;

// Makes one pixel out of several ones, as many as this in each direction. Colours that are not opaque have to be
// multiplied by their opacity.
Picture Shrink(const Picture& picture, int scale);

// Turns and mirrors a finished picture.
Picture Turn(Picture picture, const Orientation& orientation);

// How many threads are worth it for so many pixels. For a small picture that is one, because the others would need
// longer to begin than it takes to finish without them.
int ThreadsFor(int64_t pixels) noexcept;

// Shares the rows of a picture among several threads. Each is given the first one of a part, and the one after the
// last. Fewer rows than `fewest` are not worth another thread.
void WorkOnRows(int rows, const std::function<void(int first, int last)>& work, int fewest = 32);

// The same for a few things that take long, one by one. What the work throws gets here when nobody works any more.
void WorkOnParts(int parts, const std::function<void(int part)>& work);

} // namespace lc
