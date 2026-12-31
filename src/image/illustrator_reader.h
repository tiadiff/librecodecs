#pragma once

// Shows the files of Adobe Illustrator. Since version 9 they are PDF documents with more inside, and Windows can draw
// those. Explorer can show the first page of all other documents, too.

#include "common/input_stream.h"
#include "image/picture_reader.h"

namespace lc
{

class PdfDrawing;

class IllustratorReader final : public PictureReader
{
public:
    // Throws when it is an ordinary document, unless it is for a thumbnail, which has a size. Nobody looks for pictures
    // there.
    explicit IllustratorReader(std::unique_ptr<InputStream> input, int thumbnailSize = 0);
    ~IllustratorReader() override;

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return false; }
    Picture Decode(int maxSize = 0) override;

private:
    std::shared_ptr<PdfDrawing> m_drawing;
    int m_width = 0;
    int m_height = 0;
    uint8_t m_paper = 0; // how bright it is
};

} // namespace lc
