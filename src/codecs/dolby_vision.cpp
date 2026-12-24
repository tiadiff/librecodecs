#include "pch.h"

#include "codecs/dolby_vision.h"

extern "C"
{
#include <libavutil/dovi_meta.h>
}

#include <cmath>

namespace lc
{
namespace
{

using Matrix = std::array<std::array<float, 3>, 3>;

// The constants of SMPTE ST 2084.
constexpr double kM1 = 2610.0 / 16384;
constexpr double kM2 = 2523.0 / 4096 * 128;
constexpr double kC1 = 3424.0 / 4096;
constexpr double kC2 = 2413.0 / 4096 * 32;
constexpr double kC3 = 2392.0 / 4096 * 32;

// For cones whose signals do not overlap, with the white of D65 (Hunt, Pointer and Estevez).
constexpr double kConesToRgb[3][3] = {
    {3.064396767855625, -2.165961226711146, 0.1015574148869036},
    {-0.6561313054026155, 1.7855694129834121, -0.1294395103014704},
    {0.0173606335005385, -0.0472445315645399, 1.0298894699757705},
};

// Whether the pictures are in colours of their own. The others have ordinary ones, and instructions to refine them.
bool HasOwnColors(const AVDOVIRpuDataHeader& header) noexcept
{
    return header.vdr_rpu_profile == 0 && header.bl_video_full_range_flag != 0;
}

std::optional<DolbyVision::Piece> ReadPiece(const AVDOVIReshapingCurve& curve, int index, size_t component,
                                            double unit) noexcept
{
    const auto value = [&](int64_t number) { return static_cast<float>(static_cast<double>(number) * unit); };
    DolbyVision::Piece piece;
    switch (curve.mapping_idc[index])
    {
    case AV_DOVI_MAPPING_POLYNOMIAL:
        piece.constant = value(curve.poly_coef[index][0]);
        for (int power = 1; power <= std::min<int>(curve.poly_order[index], 2); ++power)
        {
            piece.factors[power - 1][component] = value(curve.poly_coef[index][power]);
        }
        return piece;
    case AV_DOVI_MAPPING_MMR:
        piece.constant = value(curve.mmr_constant[index]);
        for (int power = 1; power <= std::min<int>(curve.mmr_order[index], 3); ++power)
        {
            std::ranges::transform(curve.mmr_coef[index][power - 1], piece.factors[power - 1].begin(), value);
        }
        return piece;
    default:
        return std::nullopt;
    }
}

std::optional<DolbyVision::Curve> ReadCurve(const AVDOVIReshapingCurve& curve, size_t component,
                                            const AVDOVIRpuDataHeader& header)
{
    const int pieces = curve.num_pivots - 1;
    if (pieces < 1 || pieces > static_cast<int>(kMaxDolbyVisionPieces))
    {
        return std::nullopt;
    }
    const auto scale = [&](uint16_t pivot) { return std::ldexp(static_cast<float>(pivot), -header.bl_bit_depth); };
    DolbyVision::Curve result{.lowest = scale(curve.pivots[0]), .highest = scale(curve.pivots[pieces])};
    for (int i = 0; i < pieces; ++i)
    {
        auto piece = ReadPiece(curve, i, component, std::ldexp(1.0, -header.coef_log2_denom));
        if (!piece)
        {
            return std::nullopt;
        }
        piece->begin = scale(curve.pivots[i]);
        result.isMixed |= curve.mapping_idc[i] == AV_DOVI_MAPPING_MMR;
        result.pieces.push_back(*piece);
    }
    // They are sorted, unless the data are damaged.
    return std::ranges::is_sorted(result.pieces, {}, &DolbyVision::Piece::begin) && result.lowest <= result.highest
               ? std::optional(std::move(result))
               : std::nullopt;
}

Matrix ToMatrix(const AVRational (&values)[9]) noexcept
{
    Matrix matrix{};
    for (size_t i = 0; i < 9; ++i)
    {
        matrix[i / 3][i % 3] = static_cast<float>(av_q2d(values[i]));
    }
    return matrix;
}

// What HDR10 would say about the film and the screen it was made on.
HdrMetadata ReadStaticMetadata(const AVDOVIMetadata& metadata)
{
    const auto nits = [](uint16_t signal) { return LightOf(signal / 4095.0) * 10'000; };
    const AVDOVIColorMetadata& color = *av_dovi_get_color(&metadata);
    HdrMetadata hdr;
    if (color.source_max_pq > 0)
    {
        // The steps of the signal are not so fine that they would hit round numbers.
        hdr.maxMasteringLuminance = static_cast<uint32_t>(std::lround(nits(color.source_max_pq) / 10)) * 10;
        hdr.minMasteringLuminance = static_cast<uint32_t>(std::lround(nits(color.source_min_pq) * 10'000));
    }
    if (const AVDOVIDmData* block = av_dovi_find_level(&metadata, 6))
    {
        if (block->l6.max_luminance > 0)
        {
            hdr.maxMasteringLuminance = block->l6.max_luminance;
            hdr.minMasteringLuminance = block->l6.min_luminance;
        }
        hdr.maxContentLight = block->l6.max_cll;
        hdr.maxFrameAverageLight = block->l6.max_fall;
    }
    return hdr;
}

const AVDOVIDecoderConfigurationRecord* ConfigurationOf(const AVCodecParameters& parameters) noexcept
{
    const AVPacketSideData* side =
        av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data, AV_PKT_DATA_DOVI_CONF);
    return side && side->size >= sizeof(AVDOVIDecoderConfigurationRecord)
               ? reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(side->data)
               : nullptr;
}

} // namespace

bool HasDolbyVisionColors(const AVCodecParameters& parameters) noexcept
{
    const AVDOVIDecoderConfigurationRecord* configuration = ConfigurationOf(parameters);
    return configuration && (configuration->dv_profile == 5 ||
                             (configuration->dv_profile == 10 && configuration->dv_bl_signal_compatibility_id == 0));
}

bool IsSecondDolbyVisionLayer(const AVCodecParameters& parameters) noexcept
{
    const AVDOVIDecoderConfigurationRecord* configuration = ConfigurationOf(parameters);
    return configuration && configuration->el_present_flag && !configuration->bl_present_flag;
}

std::optional<DolbyVision> ReadDolbyVision(const AVFrame& frame)
{
    const AVFrameSideData* side = av_frame_get_side_data(&frame, AV_FRAME_DATA_DOVI_METADATA);
    if (!side)
    {
        return std::nullopt;
    }
    const auto& metadata = *reinterpret_cast<const AVDOVIMetadata*>(side->data);
    const AVDOVIRpuDataHeader& header = *av_dovi_get_header(&metadata);
    if (!HasOwnColors(header))
    {
        return std::nullopt;
    }

    DolbyVision result;
    const AVDOVIDataMapping& mapping = *av_dovi_get_mapping(&metadata);
    for (size_t i = 0; i < result.curves.size(); ++i)
    {
        auto curve = ReadCurve(mapping.curves[i], i, header);
        if (!curve || (i == 0 && curve->isMixed)) // that is only meant for the colours
        {
            return std::nullopt;
        }
        result.curves[i] = std::move(*curve);
    }

    const AVDOVIColorMetadata& color = *av_dovi_get_color(&metadata);
    std::ranges::transform(color.ycc_to_rgb_offset, result.offset.begin(),
                           [](AVRational value) { return static_cast<float>(av_q2d(value)); });
    result.toCones = ToMatrix(color.ycc_to_rgb_matrix);
    const Matrix toOtherCones = ToMatrix(color.rgb_to_lms_matrix);
    for (size_t row = 0; row < 3; ++row)
    {
        for (size_t column = 0; column < 3; ++column)
        {
            double sum = 0;
            for (size_t i = 0; i < 3; ++i)
            {
                sum += kConesToRgb[row][i] * toOtherCones[i][column];
            }
            result.toRgb[row][column] = static_cast<float>(sum);
        }
    }
    result.hdr = ReadStaticMetadata(metadata);
    return result;
}

float Evaluate(const DolbyVision::Curve& curve, size_t component, const std::array<float, 3>& values) noexcept
{
    const auto next = std::ranges::upper_bound(curve.pieces, values[component], {}, &DolbyVision::Piece::begin);
    const DolbyVision::Piece& piece = next == curve.pieces.begin() ? *next : *std::prev(next);
    float result = piece.constant;
    if (!curve.isMixed)
    {
        const float x = values[component];
        result += (piece.factors[0][component] + piece.factors[1][component] * x) * x;
    }
    else
    {
        const auto& [x, y, z] = values;
        const float terms[] = {x, y, z, x * y, x * z, y * z, x * y * z};
        for (size_t i = 0; i < std::size(terms); ++i)
        {
            const float term = terms[i];
            result += ((piece.factors[2][i] * term + piece.factors[1][i]) * term + piece.factors[0][i]) * term;
        }
    }
    return std::clamp(result, 0.0f, 1.0f);
}

ChromaSiting SitingOf(const AVFrame& frame) noexcept
{
    switch (frame.chroma_location)
    {
    case AVCHROMA_LOC_CENTER:
        return {0.5f, 0.5f};
    case AVCHROMA_LOC_TOPLEFT:
        return {0, 0};
    case AVCHROMA_LOC_TOP:
        return {0.5f, 0};
    default:
        return {0, 0.5f};
    }
}

double LightOf(double signal) noexcept
{
    const double power = std::pow(std::max(signal, 0.0), 1 / kM2);
    return std::pow(std::max(power - kC1, 0.0) / (kC2 - kC3 * power), 1 / kM1);
}

double SignalOf(double light) noexcept
{
    const double power = std::pow(std::max(light, 0.0), kM1);
    return std::pow((kC1 + kC2 * power) / (1 + kC3 * power), kM2);
}

} // namespace lc
