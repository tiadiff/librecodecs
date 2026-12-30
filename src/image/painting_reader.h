#pragma once

// Shows the files of Krita, and OpenRaster files, which several painting programs can write. Both are ZIP archives.
// They hold the layers, and also what they look like together, as a PNG file.

#include "common/input_stream.h"
#include "image/picture_reader.h"

struct IWICBitmapFrameDecode;
struct IWICImagingFactory;

namespace lc
{

class PaintingReader final : public PictureReader
{
public:
    // Throws when there is no finished picture in the file.
    explicit PaintingReader(std::unique_ptr<InputStream> input);
    ~PaintingReader() override;

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return m_hasAlpha; }
    Picture Decode(int maxSize = 0) override;

private:
    void ReadProfile(IWICImagingFactory* factory);

    wil::com_ptr<IWICBitmapFrameDecode> m_frame; // of the PNG file
    int m_width = 0;
    int m_height = 0;
    bool m_hasAlpha = false;
};

} // namespace lc
