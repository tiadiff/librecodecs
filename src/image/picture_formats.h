#pragma once

// The still pictures we open: what their files are called, and how they begin. The entries for the Windows Imaging
// Component and for Explorer are made from this as well. The control tool makes them, so nothing here may need a
// decoder: all of them would become a part of it. What reads the files is in open_picture.h.

#include "common/ffmpeg.h"

namespace lc
{

// Bytes at a certain place of a file. Only the bits that are set in the mask matter.
struct FilePattern
{
    uint32_t position = 0;
    std::string bytes;
    std::string mask;
};

// What is in a file.
enum class PictureKind : uint8_t
{
    Codec, // one that FFmpeg has a name for
    Heif,  // pictures of many kinds
    RawPhoto,
    Dicom,
    Xcf,
    Painting, // in an archive
    Dds,
    Illustrator,
    Metafile, // what Windows itself has drawn
};

struct PictureFormat
{
    std::vector<const wchar_t*> extensions;
    std::vector<const wchar_t*> mimeTypes; // the first one is the most common
    std::vector<FilePattern> patterns;
    AVCodecID codec = AV_CODEC_ID_NONE;
    PictureKind kind = PictureKind::Codec;
    std::vector<FilePattern> unknownToWindows; // if it opens the others itself, and must not ask us about them
};

bool Matches(const FilePattern& pattern, std::span<const uint8_t> beginning) noexcept;

// What programs see of us that use the Windows Imaging Component: a decoder for one or several formats.
struct ImagingClass
{
    GUID clsid;
    GUID container; // stands for the kind of file
    const wchar_t* name;
    std::vector<PictureFormat> formats;
};

const std::vector<ImagingClass>& ImagingClasses();

// Pictures that Windows opens itself when it looks into the file, but it does not know these names. So no program opens
// them, and they have no thumbnails.
struct OtherName
{
    const wchar_t* extension;
    const wchar_t* mimeType;
};

std::span<const OtherName> OtherNames() noexcept;

// Files of programs that hold a small picture of what is in them. Explorer shows it, but nothing else changes for them:
// a double click on a drawing of AutoCAD should not end in a viewer for photos.
std::span<const wchar_t* const> PreviewExtensions() noexcept;

} // namespace lc
