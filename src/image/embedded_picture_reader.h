#pragma once

// Shows a picture that is inside of another file, in a format that Windows knows.

#include "image/picture_reader.h"

struct IWICBitmapFrameDecode;
struct IWICImagingFactory;

namespace lc
{

class EmbeddedPictureReader final : public PictureReader
{
public:
    // Whether it begins like one of these pictures.
    static bool Knows(std::span<const uint8_t> data) noexcept;

    explicit EmbeddedPictureReader(std::span<const uint8_t> data);
    ~EmbeddedPictureReader() override;

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return m_hasAlpha; }
    Picture Decode(int maxSize = 0) override;

private:
    void ReadProfile(IWICImagingFactory* factory);

    wil::com_ptr<IWICBitmapFrameDecode> m_frame;
    int m_width = 0;
    int m_height = 0;
    bool m_hasAlpha = false;
};

} // namespace lc
