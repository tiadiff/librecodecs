#pragma once

// Draws SVG pictures. They consist of shapes instead of pixels, so they have no size that has to be kept.

#include "common/input_stream.h"
#include "image/picture_reader.h"

namespace lunasvg
{
class Document;
}

namespace lc
{

// Drawings are often compressed, but so are many other things.
bool IsCompressedText(std::span<const uint8_t> beginning) noexcept;

class SvgReader final : public PictureReader
{
public:
    explicit SvgReader(std::unique_ptr<InputStream> input);
    ~SvgReader() override;

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return true; }
    Picture Decode(int maxSize = 0) override;

private:
    std::unique_ptr<lunasvg::Document> m_document;
    int m_width = 0;
    int m_height = 0;
};

} // namespace lc
