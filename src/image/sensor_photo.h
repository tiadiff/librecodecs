#pragma once

// Reads what the sensors of cameras have seen. There are more than a thousand of those, and nearly every maker has
// several formats of his own. LibRaw knows them.

#include "common/input_stream.h"
#include "image/negative.h"

namespace lc
{

class SensorPhoto
{
public:
    // Throws WINCODEC_ERR_UNSUPPORTEDOPERATION when nobody has told LibRaw about the camera.
    explicit SensorPhoto(InputStream& input);

    // The size before turning.
    int Width() const noexcept { return m_width; }
    int Height() const noexcept { return m_height; }
    // How the photo has to be turned, with the numbers of Exif.
    int Orientation() const noexcept { return m_orientation; }

    // Reads the whole file.
    SensorPicture Read() const;

private:
    AVIOContext* const m_file;
    int m_width = 0;
    int m_height = 0;
    int m_orientation = 1;
};

} // namespace lc
