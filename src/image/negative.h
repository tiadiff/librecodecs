#pragma once

// Makes a photo of what the sensor of a camera has seen. The format of Adobe (DNG) says everything that is necessary
// for that, and phones often store nothing else in it. This follows the way the specification describes, and leaves out
// what only experts would miss.

#include "common/ffmpeg.h"
#include "image/camera_look.h"
#include "image/raw_tile.h"
#include "image/tiff_file.h"

#include <atomic>

namespace lc
{

// Which colour every pixel of a sensor sees: red is 0, green 1 and blue 2. This is repeated all over it.
struct MosaicPattern
{
    static constexpr int kLargest = 6; // for the cameras of Fujifilm
    int size = 2;
    std::array<uint8_t, kLargest * kLargest> colors{};

    int At(int row, int column) const noexcept
    {
        return colors[static_cast<size_t>(row % size * size + column % size)];
    }
};

// What somebody else has already read from a file.
struct SensorPicture
{
    int width = 0;
    int height = 0;
    bool isMosaic = false; // one number for every pixel instead of three
    MosaicPattern mosaic;
    std::vector<uint16_t> values; // from black to white
    std::array<float, 3> neutral = {1, 1,
                                    1}; // what the sensor has seen of something white, with 1 for the highest number
    Matrix toScreen{};       // from the colours of the camera, in which white is 1 everywhere, to ordinary ones
    bool isBalanced = false; // or nobody knows what was white
};

class Negative
{
public:
    // The properties of the photo and those of the picture that has not been developed, which may be the same ones.
    // Throws WINCODEC_ERR_UNSUPPORTEDOPERATION when there is something about it that we do not know.
    Negative(AVIOContext* file, const TiffFile& tiff, const TiffDirectory& photo, const TiffDirectory& picture);
    explicit Negative(SensorPicture picture);

    // The size before turning.
    int Width() const noexcept { return m_visible.width; }
    int Height() const noexcept { return m_visible.height; }

    // Takes only as many pixels as are necessary when the longer side does not have to be longer than `maxSize`. Throws
    // when something is missing, unless a part of the picture is better than nothing.
    FramePtr Develop(int maxSize, bool isPartEnough) const;

    // A small picture in the colours of the camera, but with white at 1 in all of them, and what is necessary to find
    // out what else the camera does. That is what the photo looks like from then on. Only for what has already been
    // read.
    LightPicture Shrink(int maxSize) const;
    SensorColors Colors() const noexcept;
    void SetLook(const CameraLook& look);

private:
    struct Rectangle
    {
        int left = 0;
        int top = 0;
        int width = 0;
        int height = 0;
    };

    // How much brighter every place has to become. The corners of a picture get less light than its middle.
    struct Gains
    {
        Rectangle area;
        int plane = 0;
        int planes = 0;
        int rowStep = 1;
        int columnStep = 1;
        int rows = 0;
        int columns = 0;
        int mapPlanes = 1;
        double rowSpacing = 0;
        double columnSpacing = 0;
        double rowOrigin = 0;
        double columnOrigin = 0;
        std::vector<float> values;
    };

    // The same, but it also depends on how bright a place is. Phones brighten the shadows with it.
    struct LocalTones
    {
        int rows = 0;
        int columns = 0;
        int steps = 0;
        double rowSpacing = 0;
        double columnSpacing = 0;
        double rowOrigin = 0;
        double columnOrigin = 0;
        std::array<float, 5> weights{}; // of red, green, blue, the darkest and the brightest of them
        std::vector<float> values;
    };

    // Some rows of the pixels that are used, and how far apart those are.
    struct Samples
    {
        int step = 1;
        int firstRow = 0;
        int width = 0;
        int height = 0;
        std::vector<uint16_t> values;
    };

    bool IsMosaic() const noexcept { return m_format.channels == 1; }
    bool IsRead() const noexcept { return !m_samples.values.empty(); }
    void ReadTiles(const TiffFile& tiff, const TiffDirectory& picture);
    void ReadLevels(const TiffFile& tiff, const TiffDirectory& picture);
    void ReadColors(const TiffFile& tiff, const TiffDirectory& photo);
    void ReadTones(const TiffFile& tiff, const TiffDirectory& photo, const TiffDirectory& picture);
    void ReadGains(const TiffFile& tiff, const TiffDirectory& picture);
    Samples ReadSamples(int step, int firstPieces, int lastPieces, std::atomic<int>& missing) const;
    std::vector<uint8_t> ReadPiece(size_t index) const;
    void StoreTile(Samples& samples, size_t index, std::span<const float> tile) const noexcept;
    void ApplyGains(Samples& samples) const;
    void DevelopRows(const Samples& samples, int step, int first, int last, AVFrame& target) const;

    AVIOContext* const m_file = nullptr;
    int m_width = 0; // of everything that is stored
    int m_height = 0;
    Rectangle m_active;  // where the sensor has seen something
    Rectangle m_visible; // what is meant to be shown, counted from there
    RawTileFormat m_format;
    struct Piece
    {
        int64_t place = 0;
        int64_t size = 0;
    };
    std::vector<Piece> m_pieces;
    int m_piecesInRow = 1;
    bool m_isTiled = false; // or it consists of strips
    int m_rowFields = 1;    // whether the rows are stored one after the other, or every second one first
    int m_columnFields = 1;
    MosaicPattern m_mosaic;
    std::vector<float> m_linear; // what the numbers mean, if they are not proportional to the light
    int m_blackRows = 1;
    int m_blackColumns = 1;
    std::vector<float> m_black;
    std::array<float, 3> m_white{};
    std::vector<Gains> m_gains;
    std::array<float, 3> m_neutral{};  // what the sensor has seen of something white
    std::array<float, 9> m_toWide{};   // from the balanced colours of the camera to very wide ones, for all the rest
    std::array<float, 9> m_toScreen{}; // from these to ordinary ones, or to those the maker of the camera likes
    float m_exposure = 1;
    LocalTones m_localTones;
    std::vector<float> m_curve; // how bright everything becomes on paper
    Samples m_samples;          // if all has been read
    bool m_isBalanced = true;
};

} // namespace lc
