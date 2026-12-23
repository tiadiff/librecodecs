#pragma once

// Reads still images in the HEIF container: HEIC photos of phones and AVIF.

#include "common/input_stream.h"
#include "image/picture.h"

namespace lc
{

// The brands that mark a file as a picture: the four characters after "ftyp".
inline constexpr std::string_view kHeifBrands[] = {"heic", "heix", "heim", "heis", "hevc", "hevx",
                                                   "mif1", "mif2", "msf1", "avif", "avis"};

// Looks at the first bytes of a file.
bool IsHeif(std::span<const uint8_t> beginning) noexcept;

class HeifReader
{
public:
    // Reads the structure of the file. Throws when there is no image in it.
    explicit HeifReader(std::unique_ptr<InputStream> input);

    // The size of the upright picture.
    int Width() const noexcept { return m_orientation.SwapsSides() ? m_height : m_width; }
    int Height() const noexcept { return m_orientation.SwapsSides() ? m_width : m_height; }
    bool HasAlpha() const noexcept { return m_alpha.IsValid(); }

    // Embedded colour profile, may be empty.
    const std::vector<uint8_t>& IccProfile() const noexcept { return m_iccProfile; }
    // Exif metadata, starting with a TIFF header; may be empty. It has no orientation, which is applied.
    const std::vector<uint8_t>& Exif() const noexcept { return m_exif; }

    // Decodes the picture, and shrinks it when it is wider or higher than `maxSize`.
    Picture Decode(int maxSize = 0);

private:
    // An image is one stream, or a grid of them.
    struct Item
    {
        const AVStream* stream = nullptr;
        const AVStreamGroup* grid = nullptr;

        bool IsValid() const noexcept { return stream || grid; }
        bool operator==(const Item&) const = default;
    };

    static Item ResolveEntry(const AVStreamGroupEntry& entry) noexcept;
    static Item ResolveGroup(const AVStreamGroup& group) noexcept;
    Item FindPrimary() const noexcept;
    Item FindAlpha(const Item& primary) const noexcept;
    void ReadSideData(const AVPacketSideData* data, int count);
    std::vector<const AVStream*> StreamsOf(const Item& item) const;
    void ReadPackets();
    std::vector<FramePtr> DecodeStreams(const std::vector<const AVStream*>& streams) const;
    FramePtr DecodeItem(const Item& item) const;

    std::unique_ptr<InputStream> m_input;
    FormatContextPtr m_context; // destroyed before m_input
    Item m_primary;
    Item m_alpha;
    int m_width = 0; // as stored
    int m_height = 0;
    Orientation m_orientation;
    std::vector<uint8_t> m_iccProfile;
    std::vector<uint8_t> m_exif;
    std::vector<PacketPtr> m_packets; // by stream index
};

} // namespace lc
