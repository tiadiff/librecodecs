#pragma once

// Raw photos: what the sensor of a camera has seen, before anything was made of it. Every maker has a format of his
// own. But nearly all of them put the finished photo into the file as well, the way the camera would have saved it as a
// JPEG file. This finds it, and what is known about it.

#include "common/input_stream.h"
#include "image/negative.h"
#include "image/tiff_file.h"

namespace lc
{

enum class PhotoCoding
{
    Jpeg,
    JpegXl,
    Plain, // three bytes for every pixel
};

struct EmbeddedPhoto
{
    int64_t place = 0;
    int64_t size = 0;
    int width = 0;
    int height = 0;
    PhotoCoding coding = PhotoCoding::Jpeg;
    std::vector<uint8_t> profile; // what its colours mean, may be empty
    std::vector<uint8_t> exif;    // may be empty
};

class RawPhotoFile
{
public:
    // Throws WINCODEC_ERR_UNKNOWNIMAGEFORMAT when it is an ordinary TIFF file.
    explicit RawPhotoFile(InputStream& input);

    // The largest one comes first. The others are the same photo in smaller sizes. There may be none.
    const std::vector<EmbeddedPhoto>& Photos() const noexcept { return m_photos; }
    // Whether the sensor has seen clearly more than there is in these photos, as far as is known.
    bool MayHaveMore() const noexcept;
    // When there is no finished photo that is large enough, and we can make one. Otherwise it is null.
    const Negative* Undeveloped() const noexcept { return m_negative.get(); }
    // How the photos have to be turned, with the numbers of Exif from 1 to 8.
    int Orientation() const noexcept { return m_orientation; }
    // Whether the colours are those of Adobe RGB, unless a profile says something else. Cameras offer this one besides
    // the ordinary ones.
    bool IsAdobeRgb() const noexcept { return m_isAdobeRgb; }
    // Whether it is in a version of the format of Adobe that the decoders of Windows do not know.
    bool IsTooNewForWindows() const noexcept { return m_isTooNewForWindows; }
    const std::vector<uint8_t>& Exif() const noexcept { return m_exif; }

private:
    struct Area
    {
        int64_t begin = 0;
        int64_t end = 0;
    };

    // A TIFF file within this one, all of whose places are counted from there.
    TiffFile OpenTiff(int64_t place);
    void ReadTiff(int64_t place, bool isKnown);
    void ReadCanonTracks();
    void ReadTrack(std::span<const uint8_t> track);
    void ReadCanonHeaps();
    bool FindInDirectory(const TiffFile& file, const TiffDirectory& directory, int64_t base);
    bool AddPhoto(int64_t place, int64_t size);
    void SearchEverywhere();
    void Search(int64_t begin, int64_t end);
    void KeepProperties(const TiffFile& file, const TiffDirectory& photo);
    void KeepProperties(const TiffFile& photoFile, const TiffDirectory& photo, const TiffFile& exifFile,
                        const TiffDirectory& exif, const TiffFile& gpsFile, const TiffDirectory& gps);

    AVIOContext* const m_file;
    const int64_t m_size;
    bool HasGoodPhoto() const noexcept;

    std::vector<EmbeddedPhoto> m_photos;
    std::unique_ptr<Negative> m_negative;
    std::vector<Area> m_rawData; // where no photo can be
    int m_tries = 0;
    int m_orientation = 0; // unknown
    int m_rawWidth = 0;
    int m_rawHeight = 0;
    bool m_isAdobeRgb = false;
    bool m_isTooNewForWindows = false;
    std::vector<uint8_t> m_exif;
};

} // namespace lc
