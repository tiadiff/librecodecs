#pragma once

// Shows the files of GIMP, for those who do not have it: puts the visible layers on top of each other.

#include "image/blend.h"
#include "image/picture_reader.h"
#include "image/xcf_file.h"

namespace lc
{

class XcfReader final : public PictureReader
{
public:
    // Throws when the file is not from GIMP.
    explicit XcfReader(std::unique_ptr<InputStream> input);

    int Width() const noexcept override { return m_file.Width(); }
    int Height() const noexcept override { return m_file.Height(); }
    bool HasAlpha() const noexcept override { return m_hasOpacity; }
    Picture Decode(int maxSize = 0) override;

private:
    // Some rows of the picture, over its whole width.
    struct Band
    {
        int top = 0;
        int bottom = 0;
        std::vector<BlendPixel> pixels;
    };

    Band NewBand(int top, int bottom) const;
    void PutLayers(Band& band, const std::vector<XcfLayer>& layers) const;
    void PutLayer(Band& band, const XcfLayer& layer, const BlendRule& rule) const;
    std::vector<BlendPixel> ReadColors(const XcfLayer& layer, const RECT& part) const;
    void ApplyMask(const XcfLayer& layer, const RECT& area, std::vector<BlendPixel>& pixels) const;
    float ReadNumber(const uint8_t* stored) const noexcept;

    PacketPtr m_data;
    XcfFile m_file;
    std::vector<float> m_shades; // for all numbers that have one byte
    bool m_hasOpacity = false;
};

} // namespace lc
