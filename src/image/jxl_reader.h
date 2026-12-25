#pragma once

// Reads JPEG XL pictures with the reference decoder, libjxl. FFmpeg has none of its own.

#include "common/input_stream.h"
#include "image/light.h"
#include "image/picture_reader.h"

#include <jxl/codestream_header.h>
#include <jxl/color_encoding.h>
#include <jxl/decode.h>

namespace lc
{

class JxlReader final : public PictureReader
{
public:
    explicit JxlReader(std::unique_ptr<InputStream> input);

    int Width() const noexcept override { return static_cast<int>(m_info.xsize); }
    int Height() const noexcept override { return static_cast<int>(m_info.ysize); }
    bool HasAlpha() const noexcept override { return m_info.alpha_bits > 0; }
    Picture Decode(int maxSize = 0) override;

private:
    struct FreeDecoder
    {
        void operator()(JxlDecoder* decoder) const noexcept { JxlDecoderDestroy(decoder); }
    };
    using DecoderPtr = std::unique_ptr<JxlDecoder, FreeDecoder>;

    // What the numbers of the decoded picture stand for.
    enum class Meaning
    {
        Color, // for an ordinary screen
        Light, // like in OpenEXR
        Hdr,   // for a screen with high dynamic range
    };

    DecoderPtr Open(int events) const;
    void ChooseColors(JxlDecoder* decoder);
    void RequestColors(JxlDecoder* decoder) const;
    std::vector<uint8_t> ReadBox(JxlDecoder* decoder) const;
    FramePtr DecodeFrame() const;

    PacketPtr m_file;
    JxlBasicInfo m_info{};
    Meaning m_meaning = Meaning::Color;
    std::optional<JxlColorEncoding> m_colors; // what we ask the decoder for, if not for those that are stored
    bool m_needsConversion = false;           // and it cannot deliver them without help
    AVColorPrimaries m_primaries = AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic m_transfer = AVCOL_TRC_UNSPECIFIED;
    std::optional<ColorMatrix> m_matrix;
};

} // namespace lc
