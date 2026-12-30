#pragma once

// Shows the picture in a file of a medical device, as bright as the file asks for. That is good enough to see what is
// in it, but not for a diagnosis: a screen has 256 shades of the thousands that were measured, and doctors look at them
// one part after the other. Of a scan with many slices, it is the one in the middle.

#include "image/dicom_file.h"
#include "image/picture_reader.h"

namespace lc
{

class DicomReader final : public PictureReader
{
public:
    // Throws when there is no picture in the file.
    explicit DicomReader(std::unique_ptr<InputStream> input);

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return false; }
    Picture Decode(int maxSize = 0) override;

private:
    std::vector<uint8_t> ReadData() const;

    DicomFile m_file;
    std::optional<Picture> m_film; // the picture of one, if there is one in the file
    int m_width = 0;
    int m_height = 0;
};

} // namespace lc
