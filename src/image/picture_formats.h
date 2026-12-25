#pragma once

// The still pictures we open: what their files are called, how they begin, and what reads them. The entries for the
// Windows Imaging Component and for Explorer are made from this as well.

#include "common/input_stream.h"
#include "image/picture_reader.h"

namespace lc
{

// Bytes at a certain place of a file. Only the bits that are set in the mask matter.
struct FilePattern
{
    uint32_t position = 0;
    std::string bytes;
    std::string mask;
};

struct PictureFormat
{
    std::vector<const wchar_t*> extensions;
    std::vector<const wchar_t*> mimeTypes; // the first one is the most common
    std::vector<FilePattern> patterns;
    std::unique_ptr<PictureReader> (*open)(std::unique_ptr<InputStream> input);
};

// What programs see of us that use the Windows Imaging Component: a decoder for one or several formats.
struct ImagingClass
{
    GUID clsid;
    GUID container; // stands for the kind of file
    const wchar_t* name;
    std::vector<PictureFormat> formats;
};

const std::vector<ImagingClass>& ImagingClasses();

// Tells by the first bytes which of the formats it is. Returns null if it is none of them.
const PictureFormat* FindPictureFormat(std::span<const PictureFormat> formats, InputStream& input);
const PictureFormat* FindPictureFormat(InputStream& input);

} // namespace lc
