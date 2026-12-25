#pragma once

// Reads the files of Photoshop. They hold the finished picture next to the layers it is made of, and only that is read.

#include "common/input_stream.h"
#include "image/picture_reader.h"

namespace lc
{

class PsdReader final : public PictureReader
{
public:
    // Reads what comes before the picture. Throws when it is none we can show.
    explicit PsdReader(std::unique_ptr<InputStream> input);

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return m_hasAlpha; }
    Picture Decode(int maxSize = 0) override;

private:
    // As they are stored.
    enum class Mode
    {
        Bitmap = 0,
        Grey = 1,
        Indexed = 2,
        Rgb = 3,
        Cmyk = 4,
        Duotone = 8, // looks grey to us: how its inks look is not documented
        Lab = 9,
    };
    enum class Compression
    {
        None = 0,
        RunLength = 1,
    };

    uint64_t Number(int bytes);
    std::vector<uint8_t> ReadBlock(int64_t size);
    void Skip(int64_t size);
    void ReadResources(int64_t size);
    void ReadLayers(int64_t size);
    int64_t RowSize() const noexcept;
    int ColorChannels() const noexcept;
    void LocateRows();
    bool ReadRow(int channel, int y, std::span<uint8_t> row);

    FramePtr ReadColors(int rows, int step);
    FramePtr ReadLight(int rows, int step);
    std::vector<uint8_t> ReadOpacity(int rows, int step);
    void ConvertColors(AVFrame& frame) const;
    Picture DecodePreview(int maxSize) const;

    std::unique_ptr<InputStream> m_input;
    int m_width = 0;
    int m_height = 0;
    int m_channels = 0;
    int m_depth = 0; // bits
    Mode m_mode = Mode::Rgb;
    bool m_isLarge = false; // PSB, whose lengths are longer
    bool m_hasAlpha = false;
    bool m_hasPicture = true;         // and not only the layers
    std::vector<uint8_t> m_palette;   // all of red, then green, then blue
    std::vector<uint8_t> m_profile;   // of the stored colours, whatever these are
    std::vector<uint8_t> m_preview;   // a small JPEG picture
    std::vector<uint8_t> m_packed;    // the row that is being read
    std::vector<int64_t> m_rowPlaces; // where compressed rows begin, and where the last one ends
    Compression m_compression = Compression::None;
    int64_t m_pixels = 0; // where they begin
};

} // namespace lc
