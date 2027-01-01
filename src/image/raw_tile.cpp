#include "pch.h"

#include "image/raw_tile.h"
#include "image/vc5.h"

#include <array>
#include <memory>

#include <jxl/decode.h>
#include <jxl/thread_parallel_runner.h>
#include <wincodec.h>

namespace lc
{
namespace
{

constexpr int kUncompressed = 1;
constexpr int kJpeg = 7;
constexpr int kVc5 = 9;
constexpr int kJpegXl = 52546;

constexpr size_t kMostSamples = size_t{1} << 28;

// --- JPEG without losses -------------------------------------------------------------------------------------------

// This kind of JPEG has little in common with that of photos. Every number is guessed from those next to it, and only
// the difference is stored. Decoders for photos do not expect two channels, which is how cameras store their mosaic.

// Reads the bits after the headers.
class BitReader
{
public:
    explicit BitReader(std::span<const uint8_t> data) noexcept : m_data(data) {}

    // The next 16 bits, which are not used up by this. After the end, there are zeros.
    uint32_t Peek() noexcept
    {
        if (m_count < 16)
        {
            Fill();
        }
        return static_cast<uint32_t>(m_bits >> (m_count - 16)) & 0xffff;
    }

    void Skip(int count) noexcept { m_count -= count; }

    // Up to 16 bits.
    uint32_t Read(int count) noexcept
    {
        const uint32_t bits = Peek() >> (16 - count);
        Skip(count);
        return bits;
    }

    bool IsAtEnd() const noexcept { return m_missing > 8; }

    // Goes on behind the next marker.
    void Restart() noexcept
    {
        m_bits = 0;
        m_count = 0;
        m_missing = 0;
        while (m_place + 1 < m_data.size() && (m_data[m_place] != 0xff || m_data[m_place + 1] == 0))
        {
            ++m_place;
        }
        m_place = std::min(m_place + 2, m_data.size());
    }

private:
    void Fill() noexcept
    {
        while (m_count <= 48)
        {
            uint8_t byte = 0;
            const bool isMarker = m_place + 1 < m_data.size() && m_data[m_place] == 0xff && m_data[m_place + 1] != 0;
            if (m_place < m_data.size() && !isMarker)
            {
                byte = m_data[m_place];
                m_place += byte == 0xff ? 2 : 1; // a zero follows, which says that this is no marker
            }
            else
            {
                ++m_missing;
            }
            m_bits = m_bits << 8 | byte;
            m_count += 8;
        }
    }

    const std::span<const uint8_t> m_data;
    size_t m_place = 0;
    uint64_t m_bits = 0;
    int m_count = 0;
    int m_missing = 0;
};

// Which bits stand for how many bits of a difference.
class HuffmanTable
{
public:
    // The number of codes for every length, and what they stand for.
    HuffmanTable(std::span<const uint8_t, 16> counts, std::span<const uint8_t> symbols) : m_entries(1 << 16)
    {
        size_t next = 0;
        size_t symbol = 0;
        for (int length = 1; length <= 16; ++length)
        {
            for (int i = 0; i < counts[static_cast<size_t>(length - 1)]; ++i, ++symbol)
            {
                const size_t size = size_t{1} << (16 - length);
                THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                            next + size > m_entries.size() || symbol >= symbols.size() || symbols[symbol] > 16);
                std::fill_n(m_entries.begin() + static_cast<ptrdiff_t>(next), size,
                            Entry{static_cast<uint8_t>(length), symbols[symbol]});
                next += size;
            }
        }
    }

    int ReadDifference(BitReader& bits) const noexcept
    {
        const Entry entry = m_entries[bits.Peek()];
        bits.Skip(entry.length);
        if (entry.symbol == 0 || entry.symbol == 16)
        {
            return entry.symbol == 0 ? 0 : 32768;
        }
        const auto value = static_cast<int>(bits.Read(entry.symbol));
        const int half = 1 << (entry.symbol - 1);
        return value >= half ? value : value - 2 * half + 1;
    }

private:
    struct Entry
    {
        uint8_t length = 16; // for bits without a meaning
        uint8_t symbol = 0;
    };
    std::vector<Entry> m_entries;
};

class LosslessJpeg
{
public:
    explicit LosslessJpeg(std::span<const uint8_t> data) : m_data(data)
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, Number(0, 2) != 0xffd8);
        size_t place = 2;
        for (;;)
        {
            const uint32_t marker = Number(place, 2);
            const size_t length = Number(place + 2, 2);
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length < 2 || place + 2 + length > data.size());
            const size_t content = place + 4;
            const size_t end = place + 2 + length;
            switch (marker)
            {
            case 0xffc3:
                ReadFrame(content);
                break;
            case 0xffc4:
                ReadTables(content, end);
                break;
            case 0xffdd:
                m_restartInterval = Number(content, 2);
                break;
            case 0xffda:
                ReadScan(content);
                m_place = end;
                return;
            default:
                THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, marker >= 0xffc0 && marker <= 0xffcf);
                break;
            }
            place = end;
        }
    }

    size_t Samples() const noexcept { return m_rowSize * m_height; }

    std::vector<uint16_t> Decode() const
    {
        std::vector<uint16_t> samples(Samples());
        BitReader bits(m_data.subspan(m_place));
        const int start = 1 << (m_bits - m_shift - 1);
        const size_t channels = m_tables.size();
        std::array<const HuffmanTable*, 4> tables{};
        std::ranges::transform(m_tables, tables.begin(), [&](size_t table) { return &*m_huffman[table]; });
        bool isFirst = true;
        for (size_t y = 0; y < m_height && !bits.IsAtEnd(); ++y)
        {
            if (m_restartInterval != 0 && y > 0 && y * m_width % m_restartInterval == 0)
            {
                bits.Restart();
                isFirst = true;
            }
            uint16_t* row = samples.data() + y * m_rowSize;
            const uint16_t* above = isFirst ? nullptr : row - m_rowSize;
            for (size_t i = 0; i < channels; ++i)
            {
                row[i] = static_cast<uint16_t>((above ? above[i] : start) + tables[i]->ReadDifference(bits));
            }
            for (size_t x = channels; x < m_rowSize; x += channels)
            {
                for (size_t i = 0; i < channels; ++i)
                {
                    const int left = row[x + i - channels];
                    const int guess = above ? Guess(left, above[x + i], above[x + i - channels]) : left;
                    row[x + i] = static_cast<uint16_t>(guess + tables[i]->ReadDifference(bits));
                }
            }
            isFirst = false;
        }
        if (m_shift > 0)
        {
            std::ranges::transform(samples, samples.begin(),
                                   [&](uint16_t sample) { return static_cast<uint16_t>(sample << m_shift); });
        }
        return samples;
    }

private:
    uint32_t Number(size_t place, size_t size) const
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, place + size > m_data.size());
        uint32_t number = 0;
        for (const uint8_t byte : m_data.subspan(place, size))
        {
            number = number << 8 | byte;
        }
        return number;
    }

    void ReadFrame(size_t place)
    {
        m_bits = static_cast<int>(Number(place, 1));
        m_height = Number(place + 1, 2);
        m_width = Number(place + 3, 2);
        const size_t channels = Number(place + 5, 1);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                    m_bits < 2 || m_bits > 16 || m_height == 0 || m_width == 0 || channels == 0 || channels > 4);
        m_names.clear();
        for (size_t i = 0; i < channels; ++i)
        {
            m_names.push_back(Number(place + 6 + 3 * i, 1));
            constexpr uint32_t kAllPixels = 0x11;
            THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, Number(place + 7 + 3 * i, 1) != kAllPixels);
        }
        m_rowSize = m_width * channels;
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, Samples() > kMostSamples);
    }

    void ReadTables(size_t place, size_t end)
    {
        constexpr size_t kLengths = 16;
        while (place < end)
        {
            const uint32_t name = Number(place, 1);
            Number(place + 1, kLengths); // is there that much?
            const auto counts = m_data.subspan(place + 1).first<kLengths>();
            size_t symbols = 0;
            for (const uint8_t count : counts)
            {
                symbols += count;
            }
            place += 1 + kLengths;
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, name >= m_huffman.size() || symbols > end - place);
            m_huffman[name].emplace(counts, m_data.subspan(place, symbols));
            place += symbols;
        }
    }

    void ReadScan(size_t place)
    {
        const size_t channels = Number(place, 1);
        THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, channels == 0 || channels != m_names.size());
        for (size_t i = 0; i < channels; ++i)
        {
            const uint32_t table = Number(place + 2 + 2 * i, 1) >> 4;
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                        Number(place + 1 + 2 * i, 1) != m_names[i] || table >= m_huffman.size() || !m_huffman[table]);
            m_tables.push_back(table);
        }
        m_guess = static_cast<int>(Number(place + 1 + 2 * channels, 1));
        m_shift = static_cast<int>(Number(place + 3 + 2 * channels, 1) & 0xf);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_guess < 1 || m_guess > 7 || m_shift >= m_bits);
        THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, m_restartInterval % m_width != 0);
    }

    int Guess(int left, int above, int aboveLeft) const noexcept
    {
        switch (m_guess)
        {
        case 1:
            return left;
        case 2:
            return above;
        case 3:
            return aboveLeft;
        case 4:
            return left + above - aboveLeft;
        case 5:
            return left + ((above - aboveLeft) >> 1);
        case 6:
            return above + ((left - aboveLeft) >> 1);
        default:
            return (left + above) >> 1;
        }
    }

    const std::span<const uint8_t> m_data;
    size_t m_place = 0; // where the numbers begin
    int m_bits = 0;
    size_t m_width = 0;
    size_t m_height = 0;
    size_t m_rowSize = 0;
    std::vector<uint32_t> m_names;
    std::array<std::optional<HuffmanTable>, 4> m_huffman;
    std::vector<size_t> m_tables; // which one every channel has
    int m_guess = 1;
    int m_shift = 0;
    size_t m_restartInterval = 0;
};

// --- JPEG XL -------------------------------------------------------------------------------------------------------

std::vector<float> ReadJpegXl(const RawTileFormat& format, std::span<const uint8_t> data, int threads)
{
    struct FreeRunner
    {
        void operator()(void* runner) const noexcept { JxlThreadParallelRunnerDestroy(runner); }
    };
    struct FreeDecoder
    {
        void operator()(JxlDecoder* decoder) const noexcept { JxlDecoderDestroy(decoder); }
    };
    const std::unique_ptr<void, FreeRunner> runner(
        threads > 1 ? JxlThreadParallelRunnerCreate(nullptr, static_cast<size_t>(threads)) : nullptr);
    const std::unique_ptr<JxlDecoder, FreeDecoder> decoder(JxlDecoderCreate(nullptr));
    THROW_IF_NULL_ALLOC(decoder.get());
    const auto check = [](JxlDecoderStatus status) { THROW_HR_IF(WINCODEC_ERR_BADIMAGE, status != JXL_DEC_SUCCESS); };
    check(JxlDecoderSubscribeEvents(decoder.get(), JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING | JXL_DEC_FULL_IMAGE));
    if (runner)
    {
        check(JxlDecoderSetParallelRunner(decoder.get(), JxlThreadParallelRunner, runner.get()));
    }
    check(JxlDecoderSetInput(decoder.get(), data.data(), data.size()));

    const JxlPixelFormat pixels{.num_channels = static_cast<uint32_t>(format.channels),
                                .data_type = JXL_TYPE_FLOAT,
                                .endianness = JXL_LITTLE_ENDIAN,
                                .align = 0};
    std::vector<float> samples(size_t{1} * format.width * format.height * format.channels);
    float highest = 0;
    for (;;)
    {
        switch (JxlDecoderProcessInput(decoder.get()))
        {
        case JXL_DEC_BASIC_INFO:
        {
            JxlBasicInfo info{};
            check(JxlDecoderGetBasicInfo(decoder.get(), &info));
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, info.xsize != static_cast<uint32_t>(format.width) ||
                                                   info.ysize != static_cast<uint32_t>(format.height) ||
                                                   info.num_color_channels != static_cast<uint32_t>(format.channels));
            // Often there is room for higher numbers than the sensor has.
            THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION,
                        info.exponent_bits_per_sample != 0 || info.bits_per_sample > 16);
            highest = static_cast<float>((1 << info.bits_per_sample) - 1);
            break;
        }
        case JXL_DEC_COLOR_ENCODING:
        {
            // The numbers have to come out as they were, whatever colours they were declared to be.
            JxlColorEncoding colors{};
            if (JxlDecoderGetColorAsEncodedProfile(decoder.get(), JXL_COLOR_PROFILE_TARGET_ORIGINAL, &colors) ==
                JXL_DEC_SUCCESS)
            {
                JxlDecoderSetOutputColorProfile(decoder.get(), &colors, nullptr, 0);
            }
            break;
        }
        case JXL_DEC_NEED_IMAGE_OUT_BUFFER:
            check(JxlDecoderSetImageOutBuffer(decoder.get(), &pixels, samples.data(), samples.size() * sizeof(float)));
            break;
        case JXL_DEC_FULL_IMAGE:
            for (float& sample : samples)
            {
                sample = sample > 0 ? std::min(sample, 1.0f) * highest : 0; // also when it is not a number
            }
            return samples;
        default:
            THROW_HR(WINCODEC_ERR_BADIMAGE);
        }
    }
}

// --- Without compression -------------------------------------------------------------------------------------------

std::vector<float> ReadUncompressed(const RawTileFormat& format, std::span<const uint8_t> data)
{
    std::vector<float> samples(size_t{1} * format.width * format.height * format.channels);
    const size_t rowSamples = size_t{1} * format.width * format.channels;
    const size_t rowBytes = (rowSamples * format.bits + 7) / 8;
    for (size_t y = 0; y < static_cast<size_t>(format.height) && (y + 1) * rowBytes <= data.size(); ++y)
    {
        const auto row = data.subspan(y * rowBytes, rowBytes);
        float* target = samples.data() + y * rowSamples;
        if (format.bits == 16)
        {
            for (size_t x = 0; x < rowSamples; ++x)
            {
                const int first = row[2 * x];
                const int second = row[2 * x + 1];
                target[x] = static_cast<float>(format.isLittleEndian ? first | second << 8 : first << 8 | second);
            }
            continue;
        }
        // One number begins in the byte where the last one has ended.
        uint32_t bits = 0;
        int count = 0;
        size_t next = 0;
        for (size_t x = 0; x < rowSamples; ++x)
        {
            while (count < format.bits)
            {
                bits = bits << 8 | row[next++];
                count += 8;
            }
            count -= format.bits;
            target[x] = static_cast<float>(bits >> count & ((1u << format.bits) - 1));
        }
    }
    return samples;
}

} // namespace

bool RawTileFormat::IsKnown() const noexcept
{
    const bool isForEverything = compression == kUncompressed || compression == kJpeg || compression == kJpegXl;
    return (isForEverything || (compression == kVc5 && channels == 1)) && width > 0 && height > 0 &&
           (channels == 1 || channels == 3) && bits >= 8 && bits <= 16 &&
           size_t{1} * width * height * channels <= kMostSamples;
}

bool RawTileFormat::DependsOnWhite() const noexcept
{
    return compression == kVc5;
}

std::vector<float> ReadRawTile(const RawTileFormat& format, std::span<const uint8_t> data, int threads)
{
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, !format.IsKnown());
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, data.empty());
    if (format.compression == kUncompressed)
    {
        return ReadUncompressed(format, data);
    }
    if (format.compression == kJpegXl)
    {
        return ReadJpegXl(format, data, threads);
    }
    if (format.compression == kVc5)
    {
        return ReadVc5({.width = format.width, .height = format.height, .mosaic = format.mosaic, .bits = format.bits},
                       data, threads > 1);
    }
    // The numbers are in the right order, but how many of them are in a row does not have to be true.
    const LosslessJpeg jpeg(data);
    std::vector<float> samples(size_t{1} * format.width * format.height * format.channels);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, jpeg.Samples() > samples.size());
    const std::vector<uint16_t> decoded = jpeg.Decode();
    std::ranges::transform(decoded, samples.begin(), [](uint16_t sample) { return static_cast<float>(sample); });
    return samples;
}

} // namespace lc
