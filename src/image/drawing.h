#pragma once

// Pictures that consist of lines and areas, as they are in the files for machines that draw, cut or sew something.

#include "image/picture_reader.h"

#include <array>

namespace lc
{

struct Drawing
{
    using Color = std::array<uint8_t, 3>; // red, green and blue

    struct Place
    {
        double x = 0;
        double y = 0; // goes up
    };
    struct Stroke
    {
        std::vector<Place> places;
        Color color{};
        double width = 0; // 0 if it is as thin as possible
        double opacity = 1;
        bool isArea = false;      // It is filled instead.
        std::vector<size_t> ends; // of the lines around an area
    };
    enum class Pen : uint8_t
    {
        Ink,
        Thread, // is round, and shines
    };
    std::vector<Stroke> strokes;
    Color paper = {255, 255, 255};
    Pen pen = Pen::Ink;
    bool isToScale = false;  // Lines are as thin as they are, even if that is less than a pixel.
    bool isInOrder = false;  // Otherwise, lines are above areas.
    double narrowest = 0.25; // How wide the paper is if it is one high, or the other way round
};

class DrawingReader final : public PictureReader
{
public:
    // Throws when there is nothing to see.
    explicit DrawingReader(Drawing drawing);

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return false; }
    Picture Decode(int maxSize = 0) override;

private:
    void FindEdges();

    Drawing m_drawing;
    Drawing::Place m_least;
    Drawing::Place m_most;
    int m_width = 0;
    int m_height = 0;
};

} // namespace lc
