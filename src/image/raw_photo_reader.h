#pragma once

// Shows raw photos of cameras and phones the way the camera would have: with the finished photo that is in the file.
// When there is none that is large enough, we make one of what the sensor has seen, if the file says how. Windows does
// the same for the format of Adobe (DNG), but only when there is a photo, and up to version 1.4, while iPhones have
// written newer ones since 2023. For all others it has a free decoder in its Store, which many do not have.

#include "common/input_stream.h"
#include "image/picture_reader.h"
#include "image/raw_photo_file.h"

namespace lc
{

class RawPhotoReader final : public PictureReader
{
public:
    // Throws when there is no photo in the file.
    explicit RawPhotoReader(std::unique_ptr<InputStream> input);

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return false; }
    Picture Decode(int maxSize = 0) override;

    bool IsTooNewForWindows() const noexcept { return m_file.IsTooNewForWindows(); }

private:
    const EmbeddedPhoto& Choose(int maxSize) const noexcept;
    std::vector<uint8_t> ReadPhoto(const EmbeddedPhoto& photo) const;
    Picture DecodePhoto(const EmbeddedPhoto& photo, int maxSize) const;

    std::unique_ptr<InputStream> m_input;
    RawPhotoFile m_file;
    Orientation m_orientation;
    int m_width = 0;
    int m_height = 0;
};

} // namespace lc
