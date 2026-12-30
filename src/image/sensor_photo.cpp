#include "pch.h"

#include "image/sensor_photo.h"
#include "image/picture.h"

#include <algorithm>
#include <atomic>
#include <cmath>

#include <wincodec.h>

#pragma warning(push, 0)
#include <libraw/libraw.h>
#pragma warning(pop)

namespace lc
{
namespace
{

constexpr float kBrightest = 65535;

// Lets LibRaw read from the streams of Windows.
class RawStream final : public LibRaw_abstract_datastream
{
public:
    explicit RawStream(AVIOContext* file) noexcept : m_file(file), m_size(avio_size(file)) {}

    int valid() override { return m_size > 0; }
    INT64 size() override { return m_size; }
    INT64 tell() override { return avio_tell(m_file); }
    int eof() override { return tell() >= m_size; }

    int read(void* target, size_t size, size_t count) override
    {
        if (size == 0 || count == 0 || count > static_cast<size_t>(INT_MAX) / size)
        {
            return 0;
        }
        const int read = avio_read(m_file, static_cast<uint8_t*>(target), static_cast<int>(size * count));
        return read > 0 ? static_cast<int>(static_cast<size_t>(read) / size) : 0;
    }

    int seek(INT64 offset, int origin) override
    {
        const INT64 start = origin == SEEK_CUR ? tell() : origin == SEEK_END ? m_size : 0;
        const INT64 target = offset > m_size - start ? m_size : std::max<INT64>(start + offset, 0);
        return avio_seek(m_file, target, SEEK_SET) < 0 ? -1 : 0;
    }

    int get_char() override
    {
        // Some look for the end again and again.
        return eof() ? EOF : avio_r8(m_file);
    }

    char* gets(char* target, int size) override
    {
        if (size < 1 || eof())
        {
            return nullptr;
        }
        int length = 0;
        while (length < size - 1)
        {
            const int character = get_char();
            if (character == EOF)
            {
                break;
            }
            target[length++] = static_cast<char>(character);
            if (character == '\n')
            {
                break;
            }
        }
        target[length] = 0;
        return target;
    }

    // Reads a number that is written as text.
    int scanf_one(const char* format, void* value) override
    {
        constexpr int kLongest = 24;
        const INT64 start = tell();
        char characters[kLongest + 1]{};
        if (start > m_size - kLongest || read(characters, 1, kLongest) != kLongest)
        {
            return 0;
        }
        const int found = sscanf_s(characters, format, value);
        int length = 0;
        if (found > 0)
        {
            const std::string_view content(characters, kLongest);
            length =
                static_cast<int>(std::min(content.find_first_of(std::string_view(" \t\n\0", 4), 1), content.size()));
        }
        seek(start + length, SEEK_SET);
        return found;
    }

private:
    AVIOContext* const m_file;
    const INT64 m_size;
};

class RawFile final : public LibRaw
{
public:
    explicit RawFile(AVIOContext* file) : LibRaw(LIBRAW_OPTIONS_NO_DATAERR_CALLBACK), m_stream(file)
    {
        constexpr unsigned kMostMegabytes = 1024; // for the numbers of the largest sensors
        imgdata.rawparams.max_raw_memory_mb = kMostMegabytes;
        // If LibRaw has to make the photo itself, this is what we need: no curve, and nothing that depends on what it
        // finds pretty.
        libraw_output_params_t& options = imgdata.params;
        options.use_camera_wb = 1;
        options.no_auto_bright = 1;
        options.gamm[0] = 1;
        options.gamm[1] = 1;
        options.output_bps = 16;
        options.user_flip = 0;
        options.user_qual = 2;      // good, and not too slow
        m_stream.seek(0, SEEK_SET); // LibRaw relies on that
        Check(open_datastream(&m_stream));
    }
    ~RawFile() override { recycle(); } // as long as there is a stream

    void Check(int result) const
    {
        THROW_IF_FAILED(result == LIBRAW_UNSUFFICIENT_MEMORY ? E_OUTOFMEMORY
                        : result == LIBRAW_FILE_UNSUPPORTED  ? WINCODEC_ERR_UNSUPPORTEDOPERATION
                        : result == LIBRAW_SUCCESS           ? S_OK
                                                             : WINCODEC_ERR_BADIMAGE);
    }

    // Leaves out what the maker does: at the edges of a sensor, not everything is as it should be.
    void Cut()
    {
        constexpr int kOfTheCamera = 1;
        adjust_to_raw_inset_crop(kOfTheCamera);
    }

    bool HasGaps() const noexcept { return libraw_internal_data.internal_output_params.zero_is_bad != 0; }

    // The colours of the pixels, if every one has one of three, in a pattern that we know, and is as high as it is
    // wide.
    std::optional<MosaicPattern> Pattern()
    {
        const libraw_image_sizes_t& sizes = imgdata.sizes;
        const libraw_iparams_t& colors = imgdata.idata;
        const bool isLarge = colors.filters == LIBRAW_XTRANS;
        if (!imgdata.rawdata.raw_image || (colors.filters <= 1000 && !isLarge) || colors.colors != 3 ||
            is_fuji_rotated() || is_phaseone_compressed() || std::abs(sizes.pixel_aspect - 1) > 0.005 ||
            sizes.left_margin + sizes.width > sizes.raw_width || sizes.top_margin + sizes.height > sizes.raw_height ||
            sizes.raw_pitch < sizeof(uint16_t) * sizes.raw_width || strncmp(colors.cdesc, "RGBG", 4) != 0)
        {
            return std::nullopt;
        }
        MosaicPattern pattern{.size = isLarge ? MosaicPattern::kLargest : 2};
        constexpr int kSeen = 2 * MosaicPattern::kLargest;
        std::array<int, 3> counts{};
        for (int i = 0; i < kSeen * kSeen; ++i)
        {
            const int row = i / kSeen;
            const int column = i % kSeen;
            const int color = COLOR(row, column) == 3 ? 1 : COLOR(row, column); // there are two greens
            uint8_t& known =
                pattern.colors[static_cast<size_t>(row % pattern.size * pattern.size + column % pattern.size)];
            if (row < pattern.size && column < pattern.size)
            {
                known = static_cast<uint8_t>(color);
            }
            if (color < 0 || color > 2 || known != color)
            {
                return std::nullopt;
            }
            ++counts[static_cast<size_t>(color)];
        }
        // As many as in the patterns of Bayer and of Fujifilm
        const int parts = isLarge ? 9 : 4;
        const bool isUsual = counts[0] == kSeen * kSeen / parts * (isLarge ? 2 : 1) && counts[2] == counts[0];
        return isUsual ? std::optional(pattern) : std::nullopt;
    }

private:
    RawStream m_stream;
};

bool IsBalanced(const libraw_colordata_t& color) noexcept
{
    const auto [least, most] = std::minmax({color.cam_mul[0], color.cam_mul[1], color.cam_mul[2]});
    constexpr float kMostUneven = 50;
    return least > 0 && most < least * kMostUneven;
}

SensorPicture CopyMosaic(RawFile& raw, const MosaicPattern& pattern)
{
    const libraw_image_sizes_t& sizes = raw.imgdata.sizes;
    const libraw_colordata_t& color = raw.imgdata.color;
    SensorPicture picture{
        .width = sizes.width,
        .height = sizes.height,
        .isMosaic = true,
        .mosaic = pattern,
        .isBalanced = IsBalanced(color),
    };
    const float* strengths = picture.isBalanced ? color.cam_mul : color.pre_mul;
    const float least = std::min({strengths[0], strengths[1], strengths[2]});
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, !(least > 0));
    for (size_t i = 0; i < 3; ++i)
    {
        picture.neutral[i] = least / strengths[i];
        for (size_t channel = 0; channel < 3; ++channel)
        {
            picture.toScreen[3 * i + channel] = color.rgb_cam[i][channel];
        }
    }

    const auto rowAt = [&](int row) {
        return raw.imgdata.rawdata.raw_image +
               size_t{1} * (row + sizes.top_margin) * sizes.raw_pitch / sizeof(uint16_t) + sizes.left_margin;
    };
    // Black is not zero, and it may be different for every colour and in some pattern.
    const unsigned patternRows = color.cblack[4];
    const unsigned patternColumns = color.cblack[5];
    const bool hasPattern =
        patternRows > 0 && patternColumns > 0 && uint64_t{patternRows} * patternColumns <= std::size(color.cblack) - 6;
    const auto blackAt = [&](int row, int column) {
        const unsigned place = hasPattern ? static_cast<unsigned>(row) % patternRows * patternColumns +
                                                static_cast<unsigned>(column) % patternColumns
                                          : 0;
        return static_cast<float>(color.black + color.cblack[raw.COLOR(row, column) & 3] +
                                  (hasPattern ? color.cblack[6 + place] : 0));
    };
    // Not all cameras go as far as is known about them, and then what is too bright for the sensor would not be white.
    std::atomic<int> highest{0};
    WorkOnRows(picture.height, [&](int first, int last) noexcept {
        uint16_t most = 0;
        for (int y = first; y < last; ++y)
        {
            most = std::max(most, *std::max_element(rowAt(y), rowAt(y) + picture.width));
        }
        for (int known = highest; known < most && !highest.compare_exchange_weak(known, most);)
        {
        }
    });
    const float black = blackAt(0, 0);
    const float usual = static_cast<float>(color.maximum) - black;
    const float seen = static_cast<float>(highest.load()) - black;
    constexpr float kPlausible = 0.75f;
    const float white = black + (seen < usual && seen > kPlausible * usual ? seen : usual);
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, !(white > black));

    // Panasonic writes a zero for a pixel that does not work. Those around it with the same colour know better.
    const bool hasGaps = raw.HasGaps() && pattern.size == 2;
    const auto guess = [&](int row, int column) {
        int sum = 0;
        int count = 0;
        for (int y = std::max(row - 2, row & 1); y <= std::min(row + 2, picture.height - 1); y += 2)
        {
            for (int x = std::max(column - 2, column & 1); x <= std::min(column + 2, picture.width - 1); x += 2)
            {
                const int value = rowAt(y)[x];
                sum += value;
                count += value != 0 ? 1 : 0;
            }
        }
        return static_cast<uint16_t>(sum / std::max(count, 1));
    };

    picture.values.resize(size_t{1} * picture.width * picture.height);
    WorkOnRows(picture.height, [&](int first, int last) noexcept {
        for (int y = first; y < last; ++y)
        {
            const uint16_t* source = rowAt(y);
            uint16_t* target = picture.values.data() + size_t{1} * y * picture.width;
            std::array<float, MosaicPattern::kLargest> levels{};
            for (int x = 0; x < pattern.size; ++x)
            {
                levels[static_cast<size_t>(x)] = blackAt(y, x);
            }
            for (int x = 0; x < picture.width; ++x)
            {
                const float level = hasPattern ? blackAt(y, x) : levels[static_cast<size_t>(x % pattern.size)];
                const uint16_t value = hasGaps && source[x] == 0 ? guess(y, x) : source[x];
                const float light = (static_cast<float>(value) - level) / std::max(white - level, 1.0f);
                target[x] = static_cast<uint16_t>(std::clamp(light, 0.0f, 1.0f) * kBrightest + 0.5f);
            }
        }
    });
    return picture;
}

// For everything else, such as the first sensors of Fujifilm, whose rows were diagonal, LibRaw also knows how to find
// the colours that are missing.
SensorPicture Process(RawFile& raw)
{
    const bool isBalanced = IsBalanced(raw.imgdata.color);
    // The colours of the sensor and everything that is brighter than white, unless there are four of them. Then these
    // become the ordinary three.
    const bool areFour = raw.imgdata.idata.colors > 3;
    raw.imgdata.params.output_color = areFour ? 1 : 0;
    raw.imgdata.params.highlight = areFour ? 0 : 1;
    raw.Check(raw.dcraw_process());
    const libraw_image_sizes_t& sizes = raw.imgdata.sizes;
    SensorPicture picture{
        .width = sizes.width,
        .height = sizes.height,
        .toScreen = {1, 0, 0, 0, 1, 0, 0, 0, 1},
        .isBalanced = isBalanced,
    };
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !raw.imgdata.image || picture.width <= 0 || picture.height <= 0);
    const libraw_colordata_t& color = raw.imgdata.color;
    const int colors = raw.imgdata.idata.colors;
    std::array<float, 3> gains = {1, 1, 1};
    if (!areFour && colors == 3)
    {
        const float least = std::min({color.pre_mul[0], color.pre_mul[1], color.pre_mul[2]});
        THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, !(least > 0));
        for (size_t i = 0; i < 3; ++i)
        {
            gains[i] = 1 / color.pre_mul[i]; // which has already been applied
            picture.neutral[i] = least / color.pre_mul[i];
            std::copy_n(color.rgb_cam[i], 3, &picture.toScreen[3 * i]);
        }
    }
    picture.values.resize(size_t{3} * picture.width * picture.height);
    WorkOnRows(picture.height, [&](int first, int last) noexcept {
        const size_t inRow = size_t{3} * picture.width;
        for (size_t i = inRow * first; i < inRow * last; ++i)
        {
            const uint16_t value = raw.imgdata.image[i / 3][colors == 1 ? 0 : i % 3];
            picture.values[i] =
                static_cast<uint16_t>(std::min(static_cast<float>(value) * gains[i % 3] + 0.5f, kBrightest));
        }
    });
    return picture;
}

} // namespace

SensorPhoto::SensorPhoto(InputStream& input) : m_file(input.Context())
{
    const auto raw = std::make_unique<RawFile>(m_file);
    // What LibRaw leaves to others, such as the library for JPEG files. It would only say so at the end.
    libraw_decoder_info_t decoder{};
    raw->Check(raw->get_decoder_info(&decoder));
    const std::string_view name = decoder.decoder_name ? decoder.decoder_name : "";
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, (decoder.decoder_flags & LIBRAW_DECODER_UNSUPPORTED_FORMAT) != 0 ||
                                                       name == "lossy_dng_load_raw()" ||
                                                       name == "kodak_jpeg_load_raw()");

    constexpr std::pair<int, int> kTurns[] = {{0, 1}, {3, 3}, {5, 8}, {6, 6}};
    const auto found = std::ranges::find(kTurns, raw->imgdata.sizes.flip, &std::pair<int, int>::first);
    m_orientation = found != std::end(kTurns) ? found->second : 1;
    raw->Cut();
    raw->Check(raw->adjust_sizes_info_only());
    m_width = raw->imgdata.sizes.iwidth;
    m_height = raw->imgdata.sizes.iheight;
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, m_width < 16 || m_height < 16);
}

SensorPicture SensorPhoto::Read() const
{
    const auto raw = std::make_unique<RawFile>(m_file);
    raw->Check(raw->unpack());
    raw->Cut();
    const auto pattern = raw->Pattern();
    return pattern ? CopyMosaic(*raw, *pattern) : Process(*raw);
}

} // namespace lc
