#pragma once

// What everything that reads still pictures has in common.

#include "image/picture.h"

namespace lc
{

class PictureReader
{
public:
    PictureReader() = default;
    virtual ~PictureReader() = default;
    PictureReader(const PictureReader&) = delete;
    PictureReader& operator=(const PictureReader&) = delete;

    // The size of the picture as it has to be shown.
    virtual int Width() const noexcept = 0;
    virtual int Height() const noexcept = 0;
    virtual bool HasAlpha() const noexcept = 0;

    // Embedded colour profile, may be empty.
    const std::vector<uint8_t>& IccProfile() const noexcept { return m_iccProfile; }
    // Exif metadata, starting with a TIFF header; may be empty. It does not ask to turn the picture, which is done.
    const std::vector<uint8_t>& Exif() const noexcept { return m_exif; }

    // Decodes the picture, and shrinks it when it is wider or higher than `maxSize`.
    virtual Picture Decode(int maxSize = 0) = 0;

protected:
    std::vector<uint8_t> m_iccProfile;
    std::vector<uint8_t> m_exif;
};

} // namespace lc
