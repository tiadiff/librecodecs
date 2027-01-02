#include "pch.h"

#include "codecs/color.h"

namespace lc
{
namespace
{

template <typename Av>
struct Pair
{
    Av av;
    uint32_t mf;
};

// Display P3, which the extension of Microsoft for HEIF uses. The headers of the SDK do not have it yet.
constexpr auto kDisplayP3 = static_cast<MFVideoPrimaries>(13);

// In each table the first row with a value wins, in both directions.

constexpr Pair<AVColorPrimaries> kPrimaries[] = {
    {AVCOL_PRI_BT709, MFVideoPrimaries_BT709},           {AVCOL_PRI_BT470M, MFVideoPrimaries_BT470_2_SysM},
    {AVCOL_PRI_BT470BG, MFVideoPrimaries_BT470_2_SysBG}, {AVCOL_PRI_SMPTE170M, MFVideoPrimaries_SMPTE170M},
    {AVCOL_PRI_SMPTE170M, MFVideoPrimaries_SMPTE_C},     {AVCOL_PRI_SMPTE240M, MFVideoPrimaries_SMPTE240M},
    {AVCOL_PRI_EBU3213, MFVideoPrimaries_EBU3213},       {AVCOL_PRI_BT2020, MFVideoPrimaries_BT2020},
    {AVCOL_PRI_SMPTE428, MFVideoPrimaries_XYZ},          {AVCOL_PRI_SMPTE431, MFVideoPrimaries_DCI_P3},
    {AVCOL_PRI_SMPTE432, MFVideoPrimaries_DCI_P3},       {AVCOL_PRI_SMPTE432, kDisplayP3}, // only for reading
};

constexpr Pair<AVColorTransferCharacteristic> kTransfer[] = {
    {AVCOL_TRC_BT709, MFVideoTransFunc_709},         {AVCOL_TRC_SMPTE170M, MFVideoTransFunc_709},
    {AVCOL_TRC_GAMMA22, MFVideoTransFunc_22},        {AVCOL_TRC_GAMMA28, MFVideoTransFunc_28},
    {AVCOL_TRC_SMPTE240M, MFVideoTransFunc_240M},    {AVCOL_TRC_LINEAR, MFVideoTransFunc_10},
    {AVCOL_TRC_LOG, MFVideoTransFunc_Log_100},       {AVCOL_TRC_LOG_SQRT, MFVideoTransFunc_Log_316},
    {AVCOL_TRC_IEC61966_2_1, MFVideoTransFunc_sRGB}, {AVCOL_TRC_BT2020_10, MFVideoTransFunc_2020},
    {AVCOL_TRC_BT2020_12, MFVideoTransFunc_2020},    {AVCOL_TRC_SMPTE2084, MFVideoTransFunc_2084},
    {AVCOL_TRC_ARIB_STD_B67, MFVideoTransFunc_HLG},  {AVCOL_TRC_BT2020_10, MFVideoTransFunc_2020_const},
};

constexpr Pair<AVColorSpace> kMatrix[] = {
    {AVCOL_SPC_BT709, MFVideoTransferMatrix_BT709},         {AVCOL_SPC_SMPTE170M, MFVideoTransferMatrix_BT601},
    {AVCOL_SPC_BT470BG, MFVideoTransferMatrix_BT601},       {AVCOL_SPC_FCC, MFVideoTransferMatrix_BT601},
    {AVCOL_SPC_SMPTE240M, MFVideoTransferMatrix_SMPTE240M}, {AVCOL_SPC_BT2020_NCL, MFVideoTransferMatrix_BT2020_10},
    {AVCOL_SPC_BT2020_CL, MFVideoTransferMatrix_BT2020_10}, {AVCOL_SPC_BT2020_NCL, MFVideoTransferMatrix_BT2020_12},
};

// "Normal" is full range and "wide" is studio range: the names of Media Foundation are misleading.
constexpr Pair<AVColorRange> kRange[] = {
    {AVCOL_RANGE_JPEG, MFNominalRange_0_255},
    {AVCOL_RANGE_MPEG, MFNominalRange_16_235},
};

constexpr Pair<AVChromaLocation> kSiting[] = {
    {AVCHROMA_LOC_LEFT, MFVideoChromaSubsampling_MPEG2},
    {AVCHROMA_LOC_CENTER, MFVideoChromaSubsampling_MPEG1},
    {AVCHROMA_LOC_TOPLEFT, MFVideoChromaSubsampling_Cosited},
};

template <typename Av, size_t N>
Av FromMf(const Pair<Av> (&table)[N], IMFAttributes* type, const GUID& key, Av unspecified)
{
    const uint32_t value = MFGetAttributeUINT32(type, key, 0);
    for (const auto& [av, mf] : table)
    {
        if (value != 0 && mf == value)
        {
            return av;
        }
    }
    return unspecified;
}

template <typename Av, size_t N>
void ToMf(const Pair<Av> (&table)[N], IMFAttributes* type, const GUID& key, Av value)
{
    for (const auto& [av, mf] : table)
    {
        if (av == value)
        {
            THROW_IF_FAILED(type->SetUINT32(key, mf));
            return;
        }
    }
}

template <typename T>
T Either(T first, T second, T unspecified) noexcept
{
    return first == unspecified ? second : first;
}

// Players of Windows do not look at the matrix. They take the one that belongs to the primaries, and when these are not
// known, they guess, wrongly in small pictures. So the primaries have to be of the same family as the matrix, whatever
// the film says: a wrong matrix is much easier to see. Only wider ones are taken for what they are.
AVColorPrimaries PrimariesToTell(const ColorDescription& color) noexcept
{
    const bool isUnknown = color.primaries == AVCOL_PRI_UNSPECIFIED;
    switch (color.matrix)
    {
    case AVCOL_SPC_BT709:
    {
        const bool isOlder = color.primaries == AVCOL_PRI_BT470M || color.primaries == AVCOL_PRI_BT470BG ||
                             color.primaries == AVCOL_PRI_SMPTE170M || color.primaries == AVCOL_PRI_SMPTE240M;
        return isUnknown || isOlder ? AVCOL_PRI_BT709 : color.primaries;
    }
    case AVCOL_SPC_BT470BG:
        return isUnknown || color.primaries == AVCOL_PRI_BT709 ? AVCOL_PRI_BT470BG : color.primaries;
    case AVCOL_SPC_SMPTE170M:
    case AVCOL_SPC_FCC:
        return isUnknown || color.primaries == AVCOL_PRI_BT709 ? AVCOL_PRI_SMPTE170M : color.primaries;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
        return isUnknown ? AVCOL_PRI_BT2020 : color.primaries;
    default:
        return color.primaries;
    }
}

uint32_t Round(AVRational value, int scale) noexcept
{
    const int64_t scaled = value.den != 0 ? av_rescale(value.num, scale, value.den) : 0;
    return static_cast<uint32_t>(std::clamp<int64_t>(scaled, 0, UINT32_MAX));
}

} // namespace

ColorDescription ColorDescription::CompletedBy(const ColorDescription& other) const noexcept
{
    return {
        .primaries = Either(primaries, other.primaries, AVCOL_PRI_UNSPECIFIED),
        .transfer = Either(transfer, other.transfer, AVCOL_TRC_UNSPECIFIED),
        .matrix = Either(matrix, other.matrix, AVCOL_SPC_UNSPECIFIED),
        .range = Either(range, other.range, AVCOL_RANGE_UNSPECIFIED),
        .siting = Either(siting, other.siting, AVCHROMA_LOC_UNSPECIFIED),
    };
}

// Windows guesses, too. But it takes the matrix of HD for everything with ten bits, and that of older television for
// films in HD without their black bars, because it only looks at the height.
ColorDescription ColorDescription::WithUsualMatrix(int width, int height) const noexcept
{
    ColorDescription result = *this;
    if (matrix == AVCOL_SPC_UNSPECIFIED && primaries == AVCOL_PRI_UNSPECIFIED)
    {
        const bool isHdr = transfer == AVCOL_TRC_SMPTE2084 || transfer == AVCOL_TRC_ARIB_STD_B67;
        const bool isHd = width >= 1280 || height > 576;
        result.matrix = isHdr ? AVCOL_SPC_BT2020_NCL : isHd ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    }
    return result;
}

bool ColorDescription::IsOlderTelevision() const noexcept
{
    switch (PrimariesToTell(*this))
    {
    case AVCOL_PRI_BT470M:
    case AVCOL_PRI_BT470BG:
    case AVCOL_PRI_SMPTE170M:
    case AVCOL_PRI_SMPTE240M:
        return true;
    default:
        return false;
    }
}

bool HdrMetadata::IsEmpty() const noexcept
{
    return !primaries && maxMasteringLuminance == 0 && maxContentLight == 0 && maxFrameAverageLight == 0;
}

ColorDescription ReadColor(IMFAttributes* type)
{
    return {
        .primaries = FromMf(kPrimaries, type, MF_MT_VIDEO_PRIMARIES, AVCOL_PRI_UNSPECIFIED),
        .transfer = FromMf(kTransfer, type, MF_MT_TRANSFER_FUNCTION, AVCOL_TRC_UNSPECIFIED),
        .matrix = FromMf(kMatrix, type, MF_MT_YUV_MATRIX, AVCOL_SPC_UNSPECIFIED),
        .range = FromMf(kRange, type, MF_MT_VIDEO_NOMINAL_RANGE, AVCOL_RANGE_UNSPECIFIED),
        .siting = FromMf(kSiting, type, MF_MT_VIDEO_CHROMA_SITING, AVCHROMA_LOC_UNSPECIFIED),
    };
}

void WriteColor(IMFAttributes* type, const ColorDescription& color)
{
    ToMf(kPrimaries, type, MF_MT_VIDEO_PRIMARIES, PrimariesToTell(color));
    ToMf(kTransfer, type, MF_MT_TRANSFER_FUNCTION, color.transfer);
    ToMf(kMatrix, type, MF_MT_YUV_MATRIX, color.matrix);
    ToMf(kRange, type, MF_MT_VIDEO_NOMINAL_RANGE, color.range);
    ToMf(kSiting, type, MF_MT_VIDEO_CHROMA_SITING, color.siting);
}

HdrMetadata ReadHdr(IMFAttributes* type)
{
    HdrMetadata metadata;
    MT_CUSTOM_VIDEO_PRIMARIES primaries{};
    if (SUCCEEDED(type->GetBlob(MF_MT_CUSTOM_VIDEO_PRIMARIES, reinterpret_cast<UINT8*>(&primaries), sizeof(primaries),
                                nullptr)))
    {
        metadata.primaries = primaries;
    }
    metadata.maxMasteringLuminance = MFGetAttributeUINT32(type, MF_MT_MAX_MASTERING_LUMINANCE, 0);
    metadata.minMasteringLuminance = MFGetAttributeUINT32(type, MF_MT_MIN_MASTERING_LUMINANCE, 0);
    metadata.maxContentLight = MFGetAttributeUINT32(type, MF_MT_MAX_LUMINANCE_LEVEL, 0);
    metadata.maxFrameAverageLight = MFGetAttributeUINT32(type, MF_MT_MAX_FRAME_AVERAGE_LUMINANCE_LEVEL, 0);
    return metadata;
}

HdrMetadata ReadHdr(const AVFrame& frame)
{
    HdrMetadata metadata;
    if (const AVFrameSideData* side = av_frame_get_side_data(&frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA))
    {
        const auto& mastering = *reinterpret_cast<const AVMasteringDisplayMetadata*>(side->data);
        if (mastering.has_primaries)
        {
            const auto value = [](AVRational number) { return static_cast<float>(av_q2d(number)); };
            metadata.primaries = MT_CUSTOM_VIDEO_PRIMARIES{
                value(mastering.display_primaries[0][0]), value(mastering.display_primaries[0][1]),
                value(mastering.display_primaries[1][0]), value(mastering.display_primaries[1][1]),
                value(mastering.display_primaries[2][0]), value(mastering.display_primaries[2][1]),
                value(mastering.white_point[0]),          value(mastering.white_point[1]),
            };
        }
        if (mastering.has_luminance)
        {
            metadata.maxMasteringLuminance = Round(mastering.max_luminance, 1);
            metadata.minMasteringLuminance = Round(mastering.min_luminance, 10'000);
        }
    }
    if (const AVFrameSideData* side = av_frame_get_side_data(&frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL))
    {
        const auto& light = *reinterpret_cast<const AVContentLightMetadata*>(side->data);
        metadata.maxContentLight = light.MaxCLL;
        metadata.maxFrameAverageLight = light.MaxFALL;
    }
    return metadata;
}

void WriteHdr(IMFAttributes* type, const HdrMetadata& metadata)
{
    if (metadata.primaries)
    {
        THROW_IF_FAILED(type->SetBlob(MF_MT_CUSTOM_VIDEO_PRIMARIES,
                                      reinterpret_cast<const UINT8*>(&*metadata.primaries),
                                      sizeof(*metadata.primaries)));
    }
    if (metadata.maxMasteringLuminance != 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_MAX_MASTERING_LUMINANCE, metadata.maxMasteringLuminance));
        THROW_IF_FAILED(type->SetUINT32(MF_MT_MIN_MASTERING_LUMINANCE, metadata.minMasteringLuminance));
    }
    if (metadata.maxContentLight != 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_MAX_LUMINANCE_LEVEL, metadata.maxContentLight));
    }
    if (metadata.maxFrameAverageLight != 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_MAX_FRAME_AVERAGE_LUMINANCE_LEVEL, metadata.maxFrameAverageLight));
    }
}

} // namespace lc
