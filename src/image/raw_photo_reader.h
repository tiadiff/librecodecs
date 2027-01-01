#pragma once

// Shows raw photos of cameras and phones the way the camera would have: with the finished photo that is in the file.
// When there is none that is large enough, we make one of what the sensor has seen. It looks like the small one, but
// has all the details. Windows opens the format of Adobe (DNG) itself, but only when there is a photo, and up to
// version 1.4, while iPhones have written newer ones since 2023. For all others it has a free decoder in its Store,
// which many do not have.

#include "common/input_stream.h"
#include "image/picture_reader.h"
#include "image/raw_photo_file.h"
#include "image/sensor_photo.h"

namespace lc
{

class RawPhotoReader final : public PictureReader
{
public:
    // Throws when there is no photo in the file. If nobody is going to ask for one that is larger than `maxSize`, it is
    // enough to look for a finished one.
    explicit RawPhotoReader(std::unique_ptr<InputStream> input, int maxSize = 0);

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return false; }
    Picture Decode(int maxSize = 0) override;

    bool IsTooNewForWindows() const noexcept { return m_file.IsTooNewForWindows(); }

private:
    const EmbeddedPhoto& Choose(int maxSize) const noexcept;
    std::vector<uint8_t> ReadPhoto(const EmbeddedPhoto& photo) const;
    std::vector<uint8_t> ProfileOf(const EmbeddedPhoto& photo) const;
    Picture DecodePhoto(const EmbeddedPhoto& photo, const RenderOptions& options) const;
    Picture DecodeFinished(const EmbeddedPhoto& photo, int maxSize) const;
    LightPicture ReadLight(const EmbeddedPhoto& photo, int maxSize) const;
    Picture DevelopSensor(int maxSize) const;

    std::unique_ptr<InputStream> m_input;
    RawPhotoFile m_file;
    std::unique_ptr<SensorPhoto> m_sensor; // when the photos in the file are small
    Orientation m_orientation;
    int m_width = 0;
    int m_height = 0;
};

} // namespace lc
