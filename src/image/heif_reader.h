#pragma once

// Reads still images in the HEIF container: HEIC photos of phones and AVIF.

#include "codecs/color.h"
#include "image/heif_file.h"
#include "image/picture.h"

namespace lc
{

// The brands that mark a file as a picture: the four characters after "ftyp". There are two for every way to code it,
// for photos and for films, and more for HEVC.
inline constexpr std::string_view kHeifBrands[] = {
    "mif1", "mif2", "msf1", "heic", "heix", "heim", "heis", "hevc", "hevx", "hevm", "hevs",
    "avif", "avis", "avci", "avcs", "vvic", "vvis", "jpeg", "jpgs", "j2ki", "j2is",
};

// Looks at the first bytes of a file.
bool IsHeif(std::span<const uint8_t> beginning) noexcept;

// A compressed picture, and what its decoder has to know.
struct CodedPicture
{
    AVCodecID codec = AV_CODEC_ID_NONE;
    std::vector<uint8_t> configuration;
    std::vector<PacketPtr> packets; // the last one is the picture, the others are those it was predicted from
    bool isComplete = true;         // the end of the file is not missing
    int operatingPoint = 0;         // AV1 can hold a picture in several versions,
    int layer = -1;                 // or in several layers; -1 is the best one
    ColorDescription color;         // more certain than what the picture says about itself
};

class HeifReader
{
public:
    // Reads the structure of the file. Throws when there is no image in it.
    explicit HeifReader(std::unique_ptr<InputStream> input);

    // The size of the picture as it has to be shown.
    int Width() const noexcept { return m_view.Upright().width; }
    int Height() const noexcept { return m_view.Upright().height; }
    bool HasAlpha() const noexcept { return m_hasAlpha; }

    // Embedded colour profile, may be empty.
    const std::vector<uint8_t>& IccProfile() const noexcept { return m_iccProfile; }
    // Exif metadata, starting with a TIFF header; may be empty. It does not ask to turn the picture, which is done.
    const std::vector<uint8_t>& Exif() const noexcept { return m_exif; }

    // Decodes the picture, and shrinks it when it is wider or higher than `maxSize`.
    Picture Decode(int maxSize = 0);

private:
    struct Size
    {
        int width = 0;
        int height = 0;
        bool operator==(const Size&) const = default;
    };

    // What is meant to be seen of a stored picture, and how it has to be turned.
    struct View
    {
        Size stored;
        int left = 0;
        int top = 0;
        Size visible;
        Orientation orientation;

        Size Upright() const noexcept;
        void Cut(HeifBoxReader aperture);
        void Apply(AVFrame& frame) const;
    };

    // How an image is made of others.
    struct Arrangement
    {
        struct Place
        {
            const HeifItem* item = nullptr;
            int left = 0;
            int top = 0;
        };
        Size size;
        uint8_t background[4] = {}; // blue, green, red and opacity
        std::vector<Place> places;
    };

    // Images are made of others, and those again. The depth keeps a damaged file from going round in circles.
    Size StoredSize(const HeifItem& item, int depth);
    View ViewOf(const HeifItem& item, int depth);
    Arrangement ArrangementOf(const HeifItem& item, int depth);
    const HeifItem& SourceOf(const HeifItem& item, int depth) const;
    const HeifItem* OpacityOf(const HeifItem& item) const;
    bool HasAlpha(const HeifItem& item, int depth);
    std::vector<uint8_t> ProfileOf(const HeifItem& item, int depth) const;
    std::vector<uint8_t> ExifOf(const HeifItem& item);

    CodedPicture ReadPicture(const HeifItem& item);
    FramePtr DecodeStored(const HeifItem& item, int depth);
    FramePtr DecodeOpacity(const HeifItem& item, const View& view, int depth);
    FramePtr DecodeTiles(const HeifItem& grid, const Arrangement& arrangement);
    Picture Arrange(const Arrangement& arrangement, bool hasAlpha, int depth);
    Picture Render(const HeifItem& item, int maxSize, int depth);
    const HeifItem* FindPreview(int maxSize);
    void OpenFilm();

    std::unique_ptr<InputStream> m_input;
    HeifFile m_file; // destroyed before m_input
    const HeifItem* m_primary = nullptr;
    CodedPicture m_film; // its first picture, if there is no other image
    View m_view;
    bool m_hasAlpha = false;
    int m_rendered = 0; // how many images one picture has needed
    std::vector<uint8_t> m_iccProfile;
    std::vector<uint8_t> m_exif;
};

} // namespace lc
