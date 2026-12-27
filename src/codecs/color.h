#pragma once

// Colour description and HDR metadata, translated between the vocabularies of FFmpeg and Media Foundation.

#include "common/ffmpeg.h"

namespace lc
{

struct ColorDescription
{
    AVColorPrimaries primaries = AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic transfer = AVCOL_TRC_UNSPECIFIED;
    AVColorSpace matrix = AVCOL_SPC_UNSPECIFIED;
    AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
    AVChromaLocation siting = AVCHROMA_LOC_UNSPECIFIED;

    bool operator==(const ColorDescription&) const = default;

    // This description, with every unspecified member taken from the other one.
    ColorDescription CompletedBy(const ColorDescription& other) const noexcept;

    // This description, with the usual matrix for the size of the pictures if nothing says which one it is.
    ColorDescription WithUsualMatrix(int width, int height) const noexcept;

    // Whether WriteColor() says that these are the colours of television before HD.
    bool IsOlderTelevision() const noexcept;
};

inline constexpr ColorDescription kHdr10{AVCOL_PRI_BT2020, AVCOL_TRC_SMPTE2084, AVCOL_SPC_BT2020_NCL, AVCOL_RANGE_MPEG};

// SMPTE ST 2086 and CTA-861.3 metadata in the units of the media type attributes.
struct HdrMetadata
{
    std::optional<MT_CUSTOM_VIDEO_PRIMARIES> primaries;
    uint32_t maxMasteringLuminance = 0; // nits
    uint32_t minMasteringLuminance = 0; // 0.0001 nits
    uint32_t maxContentLight = 0;       // nits
    uint32_t maxFrameAverageLight = 0;  // nits

    bool IsEmpty() const noexcept;
};

ColorDescription ReadColor(IMFAttributes* type);
void WriteColor(IMFAttributes* type, const ColorDescription& color);

HdrMetadata ReadHdr(IMFAttributes* type);
HdrMetadata ReadHdr(const AVFrame& frame);
void WriteHdr(IMFAttributes* type, const HdrMetadata& metadata);

} // namespace lc
