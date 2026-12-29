#pragma once

// Reads the pictures whose whole file is what a decoder of FFmpeg takes: JPEG 2000, OpenEXR, Targa and older ones.
// Those of the Amiga are the exception, where the decoder only knows a part of the file.

#include "common/input_stream.h"
#include "image/exr_header.h"
#include "image/picture_reader.h"

namespace lc
{

class CodecPictureReader final : public PictureReader
{
public:
    // Throws when there is no picture in the file.
    CodecPictureReader(std::unique_ptr<InputStream> input, AVCodecID codec);

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return m_hasAlpha; }
    Picture Decode(int maxSize = 0) override;

private:
    void ReadRest();
    void Unpack();
    void Inspect();
    CodecContextPtr Open(int reduction, AVDiscard skipped) const;
    FramePtr DecodeFrame(AVCodecContext& context) const;
    FramePtr DecodeFrame(int maxSize) const;
    void ReadProfile();
    void CheckOpacity();

    const AVCodecID m_codec;
    std::unique_ptr<InputStream> m_input; // null when all of it has been read
    PacketPtr m_file;
    ParametersPtr m_parameters; // what the rest of the file says, if the decoder does not take all of it
    FramePtr m_frame;           // already decoded, if the size is not known without that
    int m_width = 0;
    int m_height = 0;
    bool m_hasAlpha = false;
    bool m_isNegative = false;
    ExrPicture m_exr;
};

} // namespace lc
