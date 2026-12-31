#include "pch.h"

#include "image/picture_formats.h"
#include "common/guids.h"

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_literals;

FilePattern Exactly(std::string bytes, uint32_t position = 0)
{
    const size_t size = bytes.size();
    return {position, std::move(bytes), std::string(size, '\xff')};
}

// These files say what they are with four characters after "ftyp".
std::vector<FilePattern> HeifPatterns(std::initializer_list<const char*> brands)
{
    std::vector<FilePattern> patterns;
    for (const std::string brand : brands)
    {
        patterns.push_back(Exactly("ftyp" + brand, 4));
    }
    return patterns;
}

// Targa files do not begin with anything special. They are recognised by what makes sense: a palette is described if
// there is one and not otherwise, and pixels have 8, 15, 16, 24 or 32 bits.
std::vector<FilePattern> TargaPatterns()
{
    const std::string anySize(8, '\0');
    const auto pattern = [&](std::string beginning, std::string beginningMask, std::string depth,
                             std::string depthMask) {
        return FilePattern{1, std::move(beginning) + anySize + std::move(depth) + "\0"s,
                           std::move(beginningMask) + anySize + std::move(depthMask) + "\xc0"};
    };
    return {
        pattern("\x00\x02\x00\x00\x00\x00\x00"s, "\xff\xf6\xff\xff\xff\xff\xff"s, "\x00"s, "\xc7"),
        pattern("\x00\x02\x00\x00\x00\x00\x00"s, "\xff\xf6\xff\xff\xff\xff\xff"s, "\x0f"s, "\xff"),
        pattern("\x01\x01\x00\x00\x00\x00\x00"s, "\xff\xf7\x00\xff\x00\xfe\x00"s, "\x08"s, "\xff"),
    };
}

// Files that consist of pieces begin with "RIFF" or "FORM", a length, and what they are.
FilePattern Chunks(const std::string& beginning, const std::string& kind)
{
    return {0, beginning + std::string(4, '\0') + kind,
            "\xff\xff\xff\xff"s + std::string(4, '\0') + "\xff\xff\xff\xff"};
}

// One of the bits at the beginning of the first piece says that there are several pictures.
FilePattern AnimatedWebp()
{
    FilePattern pattern = Chunks("RIFF", "WEBPVP8X");
    pattern.mask.resize(pattern.bytes.size(), '\xff');
    pattern.bytes += "\0\0\0\0\x02"s;
    pattern.mask += "\0\0\0\0\x02"s;
    return pattern;
}

// The letter P, a digit or letter for the kind, and white space.
std::vector<FilePattern> PortableMapPatterns()
{
    std::vector<FilePattern> patterns;
    for (const auto& [kind, kindMask] : {std::pair{'0', '\xf8'}, std::pair{'F', '\xdf'}, std::pair{'H', '\xdf'}})
    {
        for (const auto& [space, spaceMask] : {std::pair{'\x08', '\xf8'}, std::pair{' ', '\xff'}})
        {
            patterns.push_back({0, {'P', kind, space}, {'\xff', kindMask, spaceMask}});
        }
    }
    return patterns;
}

// Archives of painting programs begin with a text that says what they are. Some have compressed it, but in a way that
// leaves it alone, and some have space for larger numbers in front of it.
std::vector<FilePattern> ArchivePatterns(const std::string& kind)
{
    const auto length = static_cast<char>(kind.size());
    std::vector<FilePattern> patterns;
    for (const std::string& space : {""s, "\x01\0\x10\0"s})
    {
        for (const std::string& compression : {""s, "\x01"s + length + '\0' + static_cast<char>(~length) + '\xff'})
        {
            FilePattern pattern = Exactly("mimetype" + space, 30);
            const size_t unknown = space.empty() ? 0 : 16;
            pattern.bytes += std::string(unknown, '\0') + compression + kind;
            pattern.mask += std::string(unknown, '\0');
            pattern.mask.resize(pattern.bytes.size(), '\xff');
            patterns.push_back(std::move(pattern));
        }
    }
    return patterns;
}

// A texture with some more bytes at certain places of its description.
struct TexturePart
{
    size_t position = 0;
    std::string bytes;
    std::string mask;
};

FilePattern Texture(const std::vector<TexturePart>& parts)
{
    FilePattern pattern = Exactly("DDS |\0\0\0"s);
    for (const TexturePart& part : parts)
    {
        pattern.bytes.resize(std::max(pattern.bytes.size(), part.position + part.bytes.size()));
        pattern.mask.resize(pattern.bytes.size());
        std::ranges::copy(part.bytes, pattern.bytes.begin() + static_cast<ptrdiff_t>(part.position));
        std::ranges::copy(part.mask, pattern.mask.begin() + static_cast<ptrdiff_t>(part.position));
    }
    return pattern;
}

// Windows opens DXT1 to DXT5, which are called BC1 to BC3 now. Its decoder does not work any more if another one was
// asked before, even if that has refused. So what these patterns leave out is not for us.
std::vector<FilePattern> TexturesUnknownToWindows()
{
    constexpr size_t kFlags = 80;
    constexpr size_t kLetters = 84;
    constexpr size_t kSides = 113;
    constexpr size_t kNumber = 128; // comes after the letters "DX10"
    constexpr size_t kNewSides = 136;
    const TexturePart isNew{kLetters, "DX10", "\xff\xff\xff\xff"};
    std::vector<FilePattern> patterns = {
        Texture({{kFlags, "\0"s, "\x04"}}), // no letters
        Texture({{kLetters, "ATI", "\xff\xff\xff"}}),
        Texture({{kLetters, "BC", "\xff\xff"}}),
        Texture({{kSides, "\x02", "\x02"}}), // cubes, of which Windows only shows one side
        Texture({isNew, {kNewSides, "\x04", "\x04"}}),
    };
    // 36, 110 to 115 and 116 are numbers instead of letters.
    for (const auto& [number, mask] : {std::pair{'\x24', '\xff'}, std::pair{'\x6e', '\xfe'}, std::pair{'\x70', '\xf8'}})
    {
        patterns.push_back(Texture({{kLetters, {number, '\0'}, {mask, '\xff'}}}));
    }
    // All new numbers but 70 to 78: those without the bit for 64, those with the one for 16 or 32, and what is left.
    for (const auto& [number, mask] : {std::pair{'\x00', '\x40'}, std::pair{'\x10', '\x10'}, std::pair{'\x20', '\x20'},
                                       std::pair{'\x40', '\xfc'}, std::pair{'\x44', '\xfe'}, std::pair{'\x4f', '\xff'}})
    {
        patterns.push_back(Texture({isNew, {kNumber, {number}, {mask}}}));
    }
    return patterns;
}

} // namespace

bool Matches(const FilePattern& pattern, std::span<const uint8_t> beginning) noexcept
{
    if (beginning.size() < pattern.position + pattern.bytes.size())
    {
        return false;
    }
    for (size_t i = 0; i < pattern.bytes.size(); ++i)
    {
        const int difference = beginning[pattern.position + i] ^ static_cast<uint8_t>(pattern.bytes[i]);
        if ((difference & static_cast<uint8_t>(pattern.mask[i])) != 0)
        {
            return false;
        }
    }
    return true;
}

const std::vector<ImagingClass>& ImagingClasses()
{
    static const std::vector<ImagingClass> classes =
        {
            {
                .clsid = CLSID_ImageDecoder,
                .container = GUID_ContainerFormatHeif,
                .name = L"LibreCodecs HEIC and AVIF Decoder",
                .formats =
                    {
                        // There are two names for every way to code the picture, for photos and for films, and more
                        // for HEVC.
                        {{L".heic", L".heif", L".hif", L".heics", L".heifs", L".avci", L".avcs"},
                         {L"image/heic", L"image/heif"},
                         HeifPatterns({"mif1", "mif2", "msf1", "heic", "heix", "heim", "heis", "hevc", "hevx", "hevm",
                                       "hevs", "avci", "avcs", "vvic", "vvis", "jpeg", "jpgs", "j2ki", "j2is"}),
                         AV_CODEC_ID_NONE,
                         PictureKind::Heif},
                        {{L".avif", L".avifs"},
                         {L"image/avif"},
                         HeifPatterns({"avif", "avis"}),
                         AV_CODEC_ID_NONE,
                         PictureKind::Heif},
                    },
            },
            {
                .clsid = CLSID_JpegXlDecoder,
                .container = CONTAINER_JpegXl,
                .name = L"LibreCodecs JPEG XL Decoder",
                .formats =
                    {
                        {{L".jxl"},
                         {L"image/jxl"},
                         {Exactly("\xff\x0a"), Exactly("\0\0\0\x0cJXL \r\n\x87\n"s)},
                         AV_CODEC_ID_JPEGXL},
                    },
            },
            {
                .clsid = CLSID_PictureDecoder,
                .container = CONTAINER_Picture,
                .name = L"LibreCodecs Picture Decoder",
                .formats =
                    {
                        {{L".psd", L".psb"},
                         {L"image/vnd.adobe.photoshop"},
                         {{0, "8BPS\0\0"s, "\xff\xff\xff\xff\xff\xfc"}},
                         AV_CODEC_ID_PSD},
                        {{L".jp2", L".j2k", L".j2c", L".jpc", L".jpx", L".jpf", L".jph", L".jhc"},
                         {L"image/jp2"},
                         {Exactly("\0\0\0\x0cjP  \r\n\x87\n"s), Exactly("\xff\x4f\xff\x51")},
                         AV_CODEC_ID_JPEG2000},
                        {{L".exr"}, {L"image/x-exr"}, {Exactly("\x76\x2f\x31\x01")}, AV_CODEC_ID_EXR},
                        {{L".hdr", L".rgbe"},
                         {L"image/vnd.radiance"},
                         {Exactly("#?RADIANCE\n"), Exactly("#?RGBE\n")},
                         AV_CODEC_ID_RADIANCE_HDR},
                        {{L".qoi"}, {L"image/qoi"}, {Exactly("qoif")}, AV_CODEC_ID_QOI},
                        {{L".pcx", L".pcc"},
                         {L"image/vnd.zbrush.pcx"},
                         {{0, "\x0a\x00\x01\x00"s, "\xff\xf8\xff\xf0"}},
                         AV_CODEC_ID_PCX},
                        // The ones for light are not listed: .pfm files usually are fonts.
                        {{L".ppm", L".pgm", L".pbm", L".pnm", L".pam"},
                         {L"image/x-portable-anymap"},
                         PortableMapPatterns(),
                         AV_CODEC_ID_PPM},
                        {{L".dpx"}, {L"image/dpx"}, {Exactly("SDPX"), Exactly("XPDS")}, AV_CODEC_ID_DPX},
                        {{L".sgi", L".rgb", L".rgba", L".bw"},
                         {L"image/sgi"},
                         {{0, "\x01\xda\x00\x00\x00\x00"s, "\xff\xff\xfe\xfc\xff\xfc"}},
                         AV_CODEC_ID_SGI},
                        {{L".ras", L".sun"},
                         {L"image/x-sun-raster"},
                         {Exactly("\x59\xa6\x6a\x95")},
                         AV_CODEC_ID_SUNRAST},
                        // Windows 11 has a decoder for these. Older versions get it from the Store, and servers do not.
                        // Of an animation, the first picture is shown.
                        {{}, {}, {AnimatedWebp()}, AV_CODEC_ID_WEBP_ANIM},
                        {{L".webp"}, {L"image/webp"}, {Chunks("RIFF", "WEBP")}, AV_CODEC_ID_WEBP},
                        {{L".jls"}, {L"image/jls"}, {Exactly("\xff\xd8\xff\xf7")}, AV_CODEC_ID_JPEGLS},
                        {{L".fits", L".fit", L".fts"}, {L"image/fits"}, {Exactly("SIMPLE  =")}, AV_CODEC_ID_FITS},
                        {{L".pcd"},
                         {L"image/x-photo-cd"},
                         {Exactly("PCD_IPI", 2048), Exactly("PCD_OPA")},
                         AV_CODEC_ID_PHOTOCD},
                        // Macintosh. The first 512 bytes were for the program that had made the picture.
                        {{L".pct", L".pict"},
                         {L"image/x-pict"},
                         {Exactly("\x00\x11\x02\xff\x0c\x00"s, 522), Exactly("\x00\x11\x02\xff\x0c\x00"s, 10)},
                         AV_CODEC_ID_QDRAW},
                        // Amiga
                        {{L".iff", L".lbm", L".ilbm"},
                         {L"image/x-ilbm"},
                         {Chunks("FORM", "ILBM"), Chunks("FORM", "PBM "), Chunks("FORM", "ACBM"),
                          Chunks("FORM", "DEEP"), Chunks("FORM", "RGB8"), Chunks("FORM", "RGBN")},
                         AV_CODEC_ID_IFF_ILBM},
                        {{L".pic"},
                         {L"image/x-pictor"},
                         {{0, "\x34\x12\0\0\0\0\0\0\0\0\0\xff"s, "\xff\xff\0\0\0\0\0\0\0\0\0\xff"s}},
                         AV_CODEC_ID_PICTOR},
                        // Unix
                        {{L".xpm"}, {L"image/x-xpixmap"}, {Exactly("/* XPM */")}, AV_CODEC_ID_XPM},
                        {{L".xbm"}, {L"image/x-xbitmap"}, {Exactly("#define "), Exactly("/* ")}, AV_CODEC_ID_XBM},
                        {{L".xwd"},
                         {L"image/x-xwindowdump"},
                         {{0, "\0\0\0\0\0\0\0\x07\0\0\0\x02"s, "\xff\xff\xff\0\xff\xff\xff\xff\xff\xff\xff\xff"s}},
                         AV_CODEC_ID_XWD},
                        // Text that describes shapes, often compressed. Other files begin like this as well, but
                        // nobody would ask what picture is in them.
                        {{L".svg", L".svgz"},
                         {L"image/svg+xml"},
                         {Exactly("<svg"), Exactly("<?xml"), Exactly("<!DOCTYPE svg"), Exactly("<!--"),
                          Exactly("\xef\xbb\xbf<svg"), Exactly("\xef\xbb\xbf<?xml"), Exactly("\x1f\x8b\x08")},
                         AV_CODEC_ID_SVG},
                        // Drawings by Windows and Office, which can also be packed. Without the size in front, the
                        // older ones begin with their version.
                        {{L".emf", L".wmf", L".emz", L".wmz"},
                         {L"image/x-emf", L"image/x-wmf"},
                         {{0, "\x01\0\0\0"s + std::string(36, '\0') + " EMF",
                           "\xff\xff\xff\xff"s + std::string(36, '\0') + "\xff\xff\xff\xff"},
                          Exactly("\xd7\xcd\xc6\x9a"),
                          Exactly("\x01\0\x09\0\0\x03"s),
                          Exactly("\x02\0\x09\0\0\x03"s),
                          Exactly("\x01\0\x09\0\0\x01"s)},
                         AV_CODEC_ID_NONE,
                         PictureKind::Metafile},
                        {{L".ai"},
                         {L"application/vnd.adobe.illustrator"},
                         {Exactly("%PDF-")},
                         AV_CODEC_ID_NONE,
                         PictureKind::Illustrator},
                        // Games
                        {{L".dds"},
                         {L"image/vnd.ms-dds"},
                         {Exactly("DDS |\0\0\0"s)},
                         AV_CODEC_ID_NONE,
                         PictureKind::Dds,
                         TexturesUnknownToWindows()},
                        // Krita and other painting programs
                        {{L".kra"},
                         {L"application/x-krita"},
                         ArchivePatterns("application/x-krita"),
                         AV_CODEC_ID_NONE,
                         PictureKind::Painting},
                        {{L".ora"},
                         {L"image/openraster"},
                         ArchivePatterns("image/openraster"),
                         AV_CODEC_ID_NONE,
                         PictureKind::Painting},
                        // GIMP
                        {{L".xcf"}, {L"image/x-xcf"}, {Exactly("gimp xcf ")}, AV_CODEC_ID_NONE, PictureKind::Xcf},
                        // Medical devices. Old files lack the beginning with the name of the format, and start with
                        // the numbers of the first elements.
                        {{L".dcm", L".dicom"},
                         {L"application/dicom"},
                         {Exactly("DICM", 128),
                          Exactly("\x08\0\x05\0CS"s),
                          Exactly("\x08\0\x08\0CS"s),
                          Exactly("\x08\0\x16\0UI"s),
                          Exactly("\x02\0\0\0UL"s),
                          Exactly("\x02\0\x10\0UI"s),
                          Exactly("\x08\0\0\0\x04\0\0\0"s),
                          {0, "\x08\0\x05\0\0\0\0\0"s, "\xff\xff\xff\xff\0\xff\xff\xff"s},
                          {0, "\x08\0\x08\0\0\0\0\0"s, "\xff\xff\xff\xff\0\xff\xff\xff"s}},
                         AV_CODEC_ID_NONE,
                         PictureKind::Dicom},
                        // Programs for modelling
                        {{L".pix"},
                         {L"image/x-pix"},
                         {Exactly("\0\0\0\x12\0\0\0\x08\0\0\0\x02\0\0\0\x02"s)},
                         AV_CODEC_ID_BRENDER_PIX},
                        {{L".als"},
                         {L"image/x-alias-pix"},
                         {Exactly("\0\0\0\0\0\x18"s, 4), Exactly("\0\0\0\0\0\x08"s, 4)},
                         AV_CODEC_ID_ALIAS_PIX},
                        {{L".tga", L".icb", L".vda", L".vst"}, {L"image/x-tga"}, TargaPatterns(), AV_CODEC_ID_TARGA},
                    },
            },
            {
                .clsid = CLSID_RawPhotoDecoder,
                .container = CONTAINER_RawPhoto,
                .name = L"LibreCodecs Raw Photo Decoder",
                .formats =
                    {
                        // Most of these are TIFF files. Windows also asks us about ordinary ones, before it looks at
                        // them itself, and the reader refuses them.
                        {{L".dng", L".cr2", L".cr3", L".crw", L".nef", L".nrw", L".arw", L".sr2", L".srf",
                          L".raf", L".rw2", L".rwl", L".orf", L".ori", L".pef", L".srw", L".3fr", L".fff",
                          L".iiq", L".mos", L".mef", L".mrw", L".dcr", L".kdc", L".erf", L".x3f", L".gpr"},
                         {L"image/x-dcraw"},
                         {Exactly("II*\0"s), Exactly("MM\0*"s), Exactly("IIRO"), Exactly("IIRS"), Exactly("MMOR"),
                          Exactly("IIU\0"s), Exactly("ftypcrx ", 4), Exactly("II\x1a\0\0\0HEAPCCDR"s),
                          Exactly("FUJIFILMCCD-RAW "), Exactly("\0MRM"s), Exactly("FOVb")},
                         AV_CODEC_ID_NONE,
                         PictureKind::RawPhoto},
                    },
            },
        };
    return classes;
}

std::span<const OtherName> OtherNames() noexcept
{
    static constexpr OtherName kNames[] = {
        // Photos for two eyes or for all directions. What Windows shows is the first picture, or all of it unrolled.
        {L".mpo", L"image/mpo"},
        {L".jps", L"image/jps"},
        {L".insp", L"image/jpeg"},
        // What a camera puts beside a film
        {L".thm", L"image/jpeg"},
        // What browsers and websites make out of names
        {L".jif", L"image/jpeg"},
        {L".jfi", L"image/jpeg"},
        {L".pjpeg", L"image/pjpeg"},
        {L".pjp", L"image/pjpeg"},
        {L".jpg_large", L"image/jpeg"},
        {L".jpg-large", L"image/jpeg"},
        {L".jpg_orig", L"image/jpeg"},
        {L".jpg-orig", L"image/jpeg"},
        {L".jpg_medium", L"image/jpeg"},
        {L".jpg_small", L"image/jpeg"},
        {L".jpeg_large", L"image/jpeg"},
        {L".png_large", L"image/png"},
        {L".png-large", L"image/png"},
        {L".png_orig", L"image/png"},
        {L".apng", L"image/apng"},
        // The brushes of Krita are pictures of what they do.
        {L".kpp", L"image/png"},
        // JPEG XR, when it was called HD Photo
        {L".hdp", L"image/vnd.ms-photo"},
    };
    return kNames;
}

std::span<const wchar_t* const> PreviewExtensions() noexcept
{
    static constexpr const wchar_t* kExtensions[] = {
        // Construction and models
        L".dwg",
        L".dwt",
        L".dxf",
        L".dwf",
        L".dwfx",
        L".sldprt",
        L".sldasm",
        L".slddrw",
        L".ipt",
        L".iam",
        L".idw",
        L".ipn",
        L".catpart",
        L".catproduct",
        L".catdrawing",
        L".prt", // NX and Creo
        L".asm", // Creo and Solid Edge
        L".par",
        L".psm",
        L".dft",
        L".f3d",
        L".rvt",
        L".rfa",
        L".3dm",
        L".skp",
        L".max",
        L".blend",
        L".fcstd",
        L".kicad_pcb",
        L".kicad_sch",
        L".brd",
        L".sch",
        L".gtl",
        L".gbl",
        L".gts",
        L".gbs",
        L".gto",
        L".gbo",
        L".gtp",
        L".gbp",
        L".gko",
        L".gm1",
        L".gml",
        L".ger",
        L".drl",
        L".step",
        L".stp",
        L".iges",
        L".igs",
        L".ifc",
        L".ifczip",
        // 3D printers and scanners
        L".stl",
        L".obj",
        L".ply",
        L".glb",
        L".vrm",
        L".gltf",
        L".fbx",
        L".3mf",
        L".amf",
        L".off",
        L".3ds",
        L".dae",
        L".zae",
        L".wrl",
        L".x3d",
        L".x3dv",
        L".vox",
        L".usdz",
        L".usdc",
        L".usda",
        L".usd",
        L".splat",
        L".spz",
        L".ksplat",
        L".sog",
        L".las",
        L".pts",
        L".xyz",
        // Apps, games and what belongs to them
        L".apk",
        L".xapk",
        L".apkm",
        L".apks",
        L".ipa",
        L".msix",
        L".msixbundle",
        L".appx",
        L".appxbundle",
        L".nupkg",
        L".crx",
        L".xpi",
        L".vsix",
        L".icns",
        L".nds",
        L".pbp",
        L".vpk",
        L".cia",
        L".3dsx",
        L".nro",
        L".mcpack",
        L".mcaddon",
        L".mcworld",
        L".mctemplate",
        L".mcstructure",
        L".litematic",
        L".schem",
        L".schematic",
        L".nbt",
        L".bbmodel",
        L".jar",
        L".sb3",
        L".sb2",
        L".unitypackage",
        L".uasset",
        L".vtf",
        L".blp",
        L".paa",
        L".ggb",
        L".mol",
        L".sdf",
        L".mol2",
        L".pdb",
        L".cif",
        L".mmcif",
        L".wsz",
        L".gcode",
        L".gco",
        L".gc",
        L".g",
        L".nc",
        L".ngc",
        L".tap",
        L".cnc",
        L".plt",
        L".hpgl",
        L".hpg",
        L".bgcode",
        L".ufp",
        L".makerbot",
        L".lbrn",
        L".lbrn2",
        L".rd",
        L".xcs",
        L".crv",
        L".crv3d",
        L".studio3",
        L".fcm",
        // Printers with resin
        L".ctb",
        L".cbddlp",
        L".photon",
        L".goo",
        L".sl1",
        L".sl1s",
        L".pws",
        L".pw0",
        L".pwx",
        L".pwmx",
        L".pwmo",
        L".pwma",
        L".pwms",
        L".pwmb",
        L".pm3",
        L".pm5",
        L".pmx2",
        // Maps
        L".gpx",
        L".kml",
        L".kmz",
        L".tcx",
        L".igc",
        L".geojson",
        L".topojson",
        L".shp",
        // Embroidery machines
        L".pes",
        L".pec",
        L".dst",
        L".dsb",
        L".dsz",
        L".jef",
        L".sew",
        L".exp",
        L".vp3",
        L".hus",
        L".vip",
        L".shv",
        L".xxx",
        L".pcs",
        L".ksm",
        L".u01",
        L".10o",
        // Design and painting
        L".cdr",
        L".cdt",
        L".indd",
        L".indt",
        L".eps",
        L".epsf",
        L".afphoto",
        L".afdesign",
        L".afpub",
        L".af",
        L".sketch",
        L".xd",
        L".fig",
        L".procreate",
        L".clip",
        L".pdn",
        L".psp",
        L".pspimage",
        L".aseprite",
        L".ase", // also colours by Adobe
        L".abr",
        L".pat",
        L".gbr", // also boards
        L".gih",
        L".brush",
        L".brushset",
        L".swatches",
        L".aco",
        L".act",
        L".gpl",
        L".woff",
        L".woff2",
        // Documents, books and comics
        L".pdf",
        L".djvu", // scanned
        L".djv",
        L".p7m", // whatever somebody has signed
        L".xml", // only electronic invoices
        L".eml",
        L".emlx",
        L".msg",
        L".oft",
        L".mht",
        L".mhtml",
        L".vcf",
        L".ics",
        L".vcs",
        L".pages",
        L".numbers",
        L".key",
        L".docx",
        L".docm",
        L".dotx",
        L".dotm",
        L".xlsx",
        L".xlsm",
        L".xlsb",
        L".xltx",
        L".xltm",
        L".pptx",
        L".pptm",
        L".ppsx",
        L".ppsm",
        L".potx",
        L".potm",
        L".doc",
        L".dot",
        L".xls",
        L".xlt",
        L".ppt",
        L".pps",
        L".pot",
        L".rtf",
        L".md",
        L".markdown",
        L".ipynb",
        L".wps", // the same by WPS Office
        L".wpt",
        L".et",
        L".ett",
        L".dps",
        L".dpt",
        L".vsdx",
        L".vsdm",
        L".vsd",
        L".hwp",
        L".hwpx",
        L".xps",
        L".oxps",
        L".odt",
        L".ott",
        L".fodt",
        L".sxw", // the same by OpenOffice.org 1
        L".ods",
        L".ots",
        L".fods",
        L".sxc",
        L".odp",
        L".otp",
        L".fodp",
        L".sxi",
        L".odg",
        L".otg",
        L".fodg",
        L".sxd",
        L".pub",
        L".xmind",
        L".mmap",
        L".mm", // and FreeMind
        L".opml",
        L".drawio",
        L".dio",
        L".excalidraw",
        L".bpmn",
        L".graphml",
        L".mscz",
        L".epub",
        L".mobi",
        L".azw",
        L".azw3",
        L".fb2",
        L".cbz",
        L".cbr",
        L".cb7",
        L".cbt",
    };
    return kExtensions;
}

} // namespace lc
