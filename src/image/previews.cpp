#include "pch.h"

#include "image/previews.h"
#include "chemistry/molecule_file.h"
#include "common/json.h"
#include "common/tags.h"
#include "common/text.h"
#include "common/unpack.h"
#include "diagrams/graph_model.h"
#include "diagrams/graphml_file.h"
#include "diagrams/process_map.h"
#include "diagrams/whiteboard.h"
#include "common/xml.h"
#include "electronics/eagle_file.h"
#include "electronics/gerber_file.h"
#include "electronics/kicad_file.h"
#include "image/app_file.h"
#include "image/atlas_file.h"
#include "image/brush_file.h"
#include "image/cloud_file.h"
#include "image/comic_file.h"
#include "image/djvu_reader.h"
#include "image/dxf_reader.h"
#include "image/embroidery_reader.h"
#include "image/font_reader.h"
#include "image/game_file.h"
#include "image/icon_file.h"
#include "image/model_reader.h"
#include "image/open_picture.h"
#include "image/package_icon.h"
#include "image/plotter_reader.h"
#include "image/scratch_file.h"
#include "image/splat_reader.h"
#include "image/sprite_reader.h"
#include "image/storage_file.h"
#include "image/texture_file.h"
#include "image/toolpath_reader.h"
#include "image/track_reader.h"
#include "image/zip_file.h"
#include "office/binary_workbook.h"
#include "office/cards.h"
#include "office/diagram.h"
#include "office/invoice.h"
#include "office/mail.h"
#include "office/markdown.h"
#include "office/metafile.h"
#include "office/mind_map.h"
#include "office/odf_file.h"
#include "office/old_slides.h"
#include "office/old_word_file.h"
#include "office/old_workbook.h"
#include "office/plain_text.h"
#include "office/printed_file.h"
#include "office/rich_text.h"
#include "office/slides.h"
#include "office/word_file.h"
#include "office/workbook.h"

#include <charconv>

extern "C"
{
#include <libavutil/avstring.h>
#include <libavutil/intreadwrite.h>
}
#include <ole2.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <zlib.h>
#include <zstd.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Bytes = std::vector<uint8_t>;

// Larger files are not read completely, only to find a small picture.
constexpr int64_t kLargestFile = 256 * 1024 * 1024;

// Shorter if the file ends before.
Bytes Read(AVIOContext* file, int64_t place, int64_t length)
{
    const int64_t size = avio_size(file);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, place < 0 || length < 0 || place > size);
    Bytes data(static_cast<size_t>(std::min(length, size - place)));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, avio_seek(file, place, SEEK_SET) < 0);
    const int read = avio_read(file, data.data(), static_cast<int>(data.size()));
    data.resize(static_cast<size_t>(std::max(read, 0)));
    return data;
}

Bytes ReadAll(AVIOContext* file)
{
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), avio_size(file) > kLargestFile);
    return Read(file, 0, kLargestFile);
}

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

std::string_view Between(std::string_view text, size_t begin, std::string_view end) noexcept
{
    return text.substr(begin, text.find(end, begin) - begin);
}

// Empty if it is damaged. Negative bits stand for data without a header, as with zlib itself.
Bytes Unpack(std::span<const uint8_t> packed, size_t size, int bits)
{
    constexpr size_t kLargest = 64 * 1024 * 1024;
    if (size == 0 || size > kLargest)
    {
        return {};
    }
    Bytes data(size);
    z_stream stream{};
    THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&stream, bits) != Z_OK);
    const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
    stream.next_in = const_cast<uint8_t*>(packed.data());
    stream.avail_in = static_cast<uInt>(packed.size());
    stream.next_out = data.data();
    stream.avail_out = static_cast<uInt>(data.size());
    const int result = inflate(&stream, Z_FINISH);
    return result == Z_STREAM_END || stream.avail_out == 0 ? data : Bytes();
}

// --- Pictures somewhere in a file -----------------------------------------------------------------------------------

constexpr std::string_view kPngBeginning = "\x89PNG\r\n\x1a\n";

// Of the picture that begins here. 0 if it has no end.
size_t LengthOfPng(std::span<const uint8_t> data) noexcept
{
    constexpr size_t kAround = 12; // the length, the name and the checksum of every part
    size_t place = kPngBeginning.size();
    while (place + kAround <= data.size())
    {
        const size_t length = AV_RB32(&data[place]);
        const uint32_t name = AV_RL32(&data[place + 4]);
        if (length > data.size() - place - kAround)
        {
            return 0;
        }
        place += kAround + length;
        if (name == MKTAG('I', 'E', 'N', 'D'))
        {
            return place;
        }
    }
    return 0;
}

enum class Which : uint8_t
{
    First,
    Last,
};

Bytes FindPng(std::span<const uint8_t> data, Which which)
{
    std::span<const uint8_t> found;
    const std::string_view text = ToText(data);
    for (size_t place = text.find(kPngBeginning); place != text.npos; place = text.find(kPngBeginning, place + 1))
    {
        if (const size_t length = LengthOfPng(data.subspan(place)))
        {
            found = data.subspan(place, length);
            if (which == Which::First)
            {
                break;
            }
            place += length - 1;
        }
    }
    return {found.begin(), found.end()};
}

// Puts the header of a file in front of a bitmap that has none.
Bytes ToBitmapFile(std::span<const uint8_t> bitmap)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, bitmap.size() < sizeof(BITMAPINFOHEADER));
    BITMAPINFOHEADER header{};
    memcpy(&header, bitmap.data(), sizeof(header));
    const uint32_t colors = header.biClrUsed != 0    ? header.biClrUsed
                            : header.biBitCount <= 8 ? 1u << header.biBitCount
                                                     : 0;
    const uint32_t masks = header.biSize == sizeof(header) && header.biCompression == BI_BITFIELDS ? 12 : 0;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, colors > 256 || header.biSize > bitmap.size());
    BITMAPFILEHEADER file{.bfType = 0x4d42}; // "BM"
    file.bfOffBits = static_cast<DWORD>(sizeof(file)) + header.biSize + masks + 4 * colors;
    file.bfSize = static_cast<DWORD>(sizeof(file) + bitmap.size());
    Bytes data(sizeof(file));
    memcpy(data.data(), &file, sizeof(file));
    data.insert(data.end(), bitmap.begin(), bitmap.end());
    return data;
}

// --- Archives -------------------------------------------------------------------------------------------------------

std::string ToString(const Bytes& data)
{
    return std::string(ToText(data));
}

bool Contains(std::string_view text, const char* part)
{
    return av_stristr(std::string(text).c_str(), part) != nullptr;
}

// Written like an address on the web, and beginning in the folder of the file that names it.
std::string ToPath(std::string_view folder, std::string_view address)
{
    std::string path(folder);
    for (size_t i = 0; i < address.size(); ++i)
    {
        int letter = 0;
        const char* const begin = address.data() + i + 1;
        if (address[i] == '%' && i + 2 < address.size() &&
            std::from_chars(begin, begin + 2, letter, 16).ptr == begin + 2)
        {
            path += static_cast<char>(letter);
            i += 2;
            continue;
        }
        path += address[i];
    }
    for (size_t up = path.find("/../"); up != path.npos; up = path.find("/../"))
    {
        const size_t before = up > 0 ? path.rfind('/', up - 1) : path.npos;
        path.erase(before == path.npos ? 0 : before + 1, up + 4 - (before == path.npos ? 0 : before + 1));
    }
    return path;
}

// The description of a book lists all of its files, and says which one is the cover. There are two ways to do that.
Bytes FindCoverOfBook(const ZipFile& archive)
{
    const auto read = [&](std::string_view name) {
        const ZipFile::Entry* entry = archive.Find(name);
        THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, entry);
        return ToString(archive.Extract(*entry));
    };
    const std::string container = read("META-INF/container.xml");
    const auto roots = TagsOf(container, "rootfile");
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, roots.empty());
    const std::string path = ToPath("", AttributeOf(roots.front(), "full-path"));
    const std::string description = read(path);
    std::string_view cover;
    for (const std::string_view tag : TagsOf(description, "meta"))
    {
        cover = AttributeOf(tag, "name") == "cover" ? AttributeOf(tag, "content") : cover;
    }
    std::string_view found;
    int best = 0;
    for (const std::string_view item : TagsOf(description, "item"))
    {
        const std::string_view id = AttributeOf(item, "id");
        const std::string_view address = AttributeOf(item, "href");
        const int rank = !AttributeOf(item, "media-type").starts_with("image/")     ? 0
                         : Contains(AttributeOf(item, "properties"), "cover-image") ? 3
                         : !cover.empty() && (id == cover || address == cover)      ? 2
                         : Contains(id, "cover") || Contains(address, "cover")      ? 1
                                                                                    : 0;
        if (rank > best)
        {
            best = rank;
            found = address;
        }
    }
    const ZipFile::Entry* entry = archive.Find(ToPath(path.substr(0, path.rfind('/') + 1), found));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, best == 0 || !entry);
    return archive.Extract(*entry);
}

// The first page, if it is a comic
Bytes FindInComic(const ZipFile& archive)
{
    std::vector<std::wstring> names;
    std::ranges::transform(archive.Entries(), std::back_inserter(names),
                           [](const ZipFile::Entry& entry) { return ToWide(entry.name.c_str()); });
    return archive.Extract(archive.Entries()[FindFirstPage(names)]);
}

// What somebody has made for Minecraft has an icon, and several of them can be in another archive. Empty if there is
// none, as with everything below.
Bytes FindInPack(const ZipFile& archive)
{
    if (const ZipFile::Entry* const icon = archive.FindBelow("pack_icon.png"))
    {
        return archive.Extract(*icon);
    }
    for (const ZipFile::Entry& entry : archive.Entries())
    {
        if (entry.name.ends_with(".mcpack"))
        {
            const Bytes data = archive.Extract(entry);
            const InnerZipFile pack(data);
            const ZipFile::Entry* const outside = (*pack).Find("pack_icon.png");
            if (const ZipFile::Entry* const icon = outside ? outside : (*pack).FindBelow("pack_icon.png"))
            {
                return (*pack).Extract(*icon);
            }
        }
    }
    return {};
}

// So have the programs that change this game, but every kind of them says at another place which picture it is.
Bytes FindIconOfMod(const ZipFile& archive)
{
    const auto extract = [&](std::string_view path) {
        path.remove_prefix(path.starts_with("./"sv) ? 2 : path.starts_with('/') ? 1 : 0);
        const ZipFile::Entry* const entry = path.empty() ? nullptr : archive.Find(path);
        return entry ? archive.Extract(*entry) : Bytes();
    };
    for (const std::string_view name : {"fabric.mod.json"sv, "quilt.mod.json"sv})
    {
        if (const ZipFile::Entry* const about = archive.Find(name))
        {
            const Bytes text = archive.Extract(*about);
            const Json root = Json::Parse(ToText(text));
            const Json& usual = root["icon"];
            const Json& icon = usual.IsNothing() ? root["quilt_loader"]["metadata"]["icon"] : usual;
            // If there is one for every size, the largest one is the last.
            return extract(icon.Items().empty() ? icon.Text() : icon.Items().back().Text());
        }
    }
    for (const std::string_view name : {"META-INF/neoforge.mods.toml"sv, "META-INF/mods.toml"sv, "mcmod.info"sv})
    {
        const ZipFile::Entry* const about = archive.Find(name);
        const Bytes data = about ? archive.Extract(*about) : Bytes();
        const std::string_view text = ToText(data);
        const size_t value = text.find_first_of(":=", text.find("logoFile"sv));
        const size_t begin = text.find_first_of("\"'", value);
        Bytes icon = begin != text.npos ? extract(Between(text, begin + 1, text.substr(begin, 1))) : Bytes();
        if (!icon.empty())
        {
            return icon;
        }
    }
    const auto icon = std::ranges::find_if(archive.Entries(), [](const ZipFile::Entry& entry) {
        return entry.name.starts_with("assets/"sv) && entry.name.ends_with("/icon.png"sv) &&
               std::ranges::count(entry.name, '/') == 2;
    });
    return icon != archive.Entries().end() ? archive.Extract(*icon) : extract("pack.png"sv);
}

// Extensions of browsers and of Visual Studio Code have a list of what is in them.
Bytes FindIconOfExtension(const ZipFile& archive)
{
    for (const std::string_view name : {"manifest.json"sv, "extension/package.json"sv})
    {
        const ZipFile::Entry* const about = archive.Find(name);
        if (!about)
        {
            continue;
        }
        const Bytes text = archive.Extract(*about);
        std::string_view description = ToText(text);
        description.remove_prefix(description.starts_with("\xef\xbb\xbf"sv) ? 3 : 0);
        const Json root = Json::Parse(description);
        const Json& usual = root["icons"];
        const Json& button = root["action"]["default_icon"];
        const Json& older = root["browser_action"]["default_icon"];
        const Json& icons = !usual.Items().empty() ? usual : !button.IsNothing() ? button : older;
        // There is one for every size, and the largest one is the last.
        std::string_view path = root["icon"].IsNothing() ? icons.Text() : root["icon"].Text();
        path = !root["icon"].IsNothing() || icons.Items().empty() ? path : icons.Items().back().Text();
        path.remove_prefix(path.starts_with("./"sv) ? 2 : path.starts_with('/') ? 1 : 0);
        const std::string folder(name.substr(0, name.rfind('/') + 1));
        if (const ZipFile::Entry* const entry = archive.Find(folder + std::string(path)))
        {
            return archive.Extract(*entry);
        }
    }
    return {};
}

// Chrome puts a signature in front of the archive.
Bytes FindInChromeExtension(AVIOContext* file)
{
    const Bytes header = Read(file, 0, 16);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, header.size() < 16);
    const int64_t begin = AV_RL32(&header[4]) == 2 ? int64_t{16} + AV_RL32(&header[8]) + AV_RL32(&header[12])
                                                   : int64_t{12} + AV_RL32(&header[8]);
    const Bytes data = Read(file, begin, kLargestFile);
    return FindIconOfExtension(*InnerZipFile(data));
}

// What Autodesk makes for printing and sending has a picture of every sheet, and a list that tells which file it is.
Bytes FindInPublished(const ZipFile& archive)
{
    for (const ZipFile::Entry& list : archive.Entries())
    {
        if (!list.name.ends_with("/descriptor.xml") || !Contains(list.name, "com.autodesk.dwf."))
        {
            continue;
        }
        const Bytes data = archive.Extract(list);
        const Xml sheet = Xml::Parse(ToText(data));
        for (const Xml& resource : sheet.Find("Resources").Items())
        {
            std::string name(resource["role"] == "thumbnail"sv ? resource["href"] : ""sv);
            std::ranges::replace(name, '\\', '/');
            const size_t begin = name.starts_with('/') ? 1 : 0;
            const ZipFile::Entry* const picture = archive.Find(std::string_view(name).substr(begin));
            if (picture)
            {
                return archive.Extract(*picture);
            }
        }
    }
    return {};
}

// There, the archive has its version in front.
Bytes FindInDesignWebFormat(AVIOContext* file)
{
    return FindInPublished(ZipFile(file));
}

Bytes FindInArchive(AVIOContext* file)
{
    const ZipFile archive(file);
    // The better ones come first.
    for (const std::string_view name : {
             "preview.jpg"sv,             // Pages, Numbers and Keynote
             "QuickLook/Thumbnail.jpg"sv, // and their older versions
             "QuickLook/Thumbnail.png"sv, // Procreate
             "previews/preview.png"sv,    // Sketch
             "preview.png"sv,             // Adobe XD
             "thumbnail.png"sv,           // Figma and others
             "Metadata/plate_1.png"sv,    // models for 3D printers
             "Metadata/thumbnail.png"sv,
             "/Metadata/thumbnail.png"sv, // what 3D printers of UltiMaker and MakerBot get
             "isometric_thumbnail_640x640.png"sv,
             "thumbnail_320x200.png"sv,
             "thumbnail/thumbnail400x400.png"sv, // and those with resin by Prusa
             "previews/thumbnail.png"sv,         // CorelDRAW
             "metadata/thumbnails/thumbnail.bmp"sv,
             "Thumbnails/thumbnail.png"sv, // OpenDocument, FreeCAD and XMind
             "docProps/thumbnail.jpeg"sv,  // Office
             "docProps/thumbnail.png"sv,
             "docProps/thumbnail.emf"sv,
             "docProps/thumbnail.wmf"sv,
             "Documents/1/Metadata/Page1_Thumbnail.JPG"sv, // something printed
             "geogebra_thumbnail.png"sv,
             "sce_sys/icon0.png"sv, // programs for the PlayStation Vita
             "world_icon.jpeg"sv,   // Minecraft
             "pack_icon.png"sv,
             "main.bmp"sv, // the skins of Winamp
             "icon.png"sv, // apps for phones that consist of several files
         })
    {
        if (const ZipFile::Entry* entry = archive.Find(name))
        {
            return archive.Extract(*entry);
        }
    }
    for (const auto& find : {FindInPack, FindIconOfMod, FindIconOfExtension, FindInPublished})
    {
        if (Bytes icon = find(archive); !icon.empty())
        {
            return icon;
        }
    }
    if (const ZipFile::Entry* entry = archive.FindBelow("Previews/small.png")) // Fusion
    {
        return archive.Extract(*entry);
    }
    if (HasModel(archive))
    {
        return {}; // but it can be drawn
    }
    return archive.Find("META-INF/container.xml") ? FindCoverOfBook(archive) : FindInComic(archive);
}

// --- Drawings -------------------------------------------------------------------------------------------------------

Bytes FindInAutoCad(AVIOContext* file)
{
    constexpr std::string_view kMark = "\x1f\x25\x6d\x07\xd4\x36\x28\x28\x9d\x57\xca\x3f\x9d\x44\x10\x2b"sv;
    constexpr size_t kCount = 20;
    constexpr size_t kEntry = 9;
    constexpr uint8_t kBitmap = 2;
    constexpr uint8_t kPng = 6;
    const Bytes beginning = Read(file, 0, 17);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, beginning.size() < 17);
    const Bytes list = Read(file, AV_RL32(&beginning[13]), kCount + 1 + kEntry * 255);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, list.size() <= kCount || !ToText(list).starts_with(kMark));
    for (const uint8_t wanted : {kPng, kBitmap})
    {
        for (size_t i = 0, place = kCount + 1; i < list[kCount] && place + kEntry <= list.size(); ++i, place += kEntry)
        {
            if (list[place] == wanted)
            {
                const Bytes picture = Read(file, AV_RL32(&list[place + 1]), AV_RL32(&list[place + 5]));
                return wanted == kPng ? picture : ToBitmapFile(picture);
            }
        }
    }
    return {};
}

// Programs of Adobe describe their files in a language for that, and a picture is a part of the description.
Bytes FindInDescription(std::string_view text)
{
    constexpr std::string_view kName = "GImg:image";
    const size_t place = text.find(kName);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, place == text.npos);
    const size_t begin = text.find_first_of(">\"", place);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, begin == text.npos);
    std::string picture(Between(text, begin + 1, text[begin] == '>' ? "<"sv : "\""sv));
    constexpr std::string_view kLineEnd = "&#xA;"; // these letters would be taken for a part of it
    for (size_t end = picture.find(kLineEnd); end != picture.npos; end = picture.find(kLineEnd, end))
    {
        picture.erase(end, kLineEnd.size());
    }
    return FromBase64(picture);
}

// Behind its own pages, the file has some large pieces. One of them is the description.
Bytes FindInDesign(AVIOContext* file)
{
    constexpr std::string_view kPiece = "\xde\x39\x39\x79\x51\x88\x4b\x6c\x8e\x63\xee\xf8\xae\xe0\xdd\x38"sv;
    constexpr int64_t kPage = 4096;
    constexpr size_t kPageCount = 280;
    constexpr size_t kChanges = 264;
    constexpr int64_t kAround = 32;
    constexpr int kMostPieces = 1000;
    const Bytes pages = Read(file, 0, 2 * kPage);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, static_cast<int64_t>(pages.size()) < 2 * kPage);
    const bool isSecondNewer = AV_RL64(&pages[kPage + kChanges]) > AV_RL64(&pages[kChanges]);
    int64_t place = kPage * AV_RL32(&pages[(isSecondNewer ? kPage : 0) + kPageCount]);
    for (int i = 0; i < kMostPieces; ++i)
    {
        const Bytes header = Read(file, place, kAround);
        if (static_cast<int64_t>(header.size()) < kAround || !ToText(header).starts_with(kPiece))
        {
            break;
        }
        const int64_t length = AV_RL32(&header[24]);
        const Bytes beginning = Read(file, place + kAround, 64);
        if (ToText(beginning).find("<?xpacket") != std::string_view::npos && length < kLargestFile)
        {
            return FindInDescription(ToText(Read(file, place + kAround, length)));
        }
        place += length + 2 * kAround;
    }
    return {};
}

// Nobody in Windows can draw what these say. But many have a picture in front or behind, or a description.
Bytes FindInPostScript(AVIOContext* file)
{
    constexpr int64_t kEnough = 16 * 1024 * 1024;
    constexpr size_t kPicture = 20;
    const Bytes header = Read(file, 0, 30);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, header.size() < 30);
    const bool hasList = header[0] == 0xc5;
    if (hasList && AV_RL32(&header[kPicture + 4]) != 0)
    {
        return Read(file, AV_RL32(&header[kPicture]), AV_RL32(&header[kPicture + 4]));
    }
    return FindInDescription(ToText(Read(file, 0, kEnough)));
}

// Files of CorelDRAW until version 13 consist of pieces, and one of the first is a bitmap.
Bytes FindInCorel(AVIOContext* file)
{
    constexpr int64_t kEnough = 1024 * 1024;
    constexpr size_t kFirstPiece = 12;
    const Bytes data = Read(file, 0, kEnough);
    for (size_t place = kFirstPiece; place + 12 <= data.size();)
    {
        const uint32_t length = AV_RL32(&data[place + 4]);
        if (length > data.size() - place - 8)
        {
            break;
        }
        if (AV_RL32(&data[place]) == MKTAG('D', 'I', 'S', 'P') && length > 4)
        {
            return ToBitmapFile(std::span(data).subspan(place + 12, length - 4));
        }
        place += 8 + size_t{length} + length % 2;
    }
    return {};
}

// PaintShop Pro stores one or two finished pictures as JPEG.
Bytes FindInPaintShop(AVIOContext* file)
{
    constexpr int64_t kEnough = 64 * 1024 * 1024;
    constexpr std::string_view kPicture = "~BK\0\x12\0"sv;
    constexpr size_t kHeader = 24;
    const Bytes data = Read(file, 0, kEnough);
    const std::string_view text = ToText(data);
    std::span<const uint8_t> found;
    for (size_t place = text.find(kPicture); place != text.npos; place = text.find(kPicture, place + 1))
    {
        const size_t begin = place + kHeader;
        if (begin < data.size() && AV_RL32(&data[place + 14]) <= data.size() - begin)
        {
            const auto picture = std::span(data).subspan(begin, AV_RL32(&data[place + 14]));
            found = picture.size() > found.size() ? picture : found;
        }
    }
    return {found.begin(), found.end()};
}

// --- Models ---------------------------------------------------------------------------------------------------------

// A bitmap somewhere in other data, for example in one of the drawings that Windows itself used to store.
Bytes FindBitmap(std::span<const uint8_t> data)
{
    constexpr std::string_view kBeginning = "\x28\0\0\0"sv; // the length of the header
    constexpr int32_t kLongestSide = 4096;
    const std::string_view text = ToText(data);
    for (size_t place = text.find(kBeginning); place != text.npos; place = text.find(kBeginning, place + 1))
    {
        BITMAPINFOHEADER header{};
        if (data.size() - place < sizeof(header))
        {
            break;
        }
        memcpy(&header, &data[place], sizeof(header));
        const bool isPossible =
            header.biPlanes == 1 && header.biWidth > 0 && header.biWidth <= kLongestSide && header.biHeight > 0 &&
            header.biHeight <= kLongestSide &&
            (header.biBitCount == 4 || header.biBitCount == 8 || header.biBitCount == 24 || header.biBitCount == 32) &&
            (header.biCompression == BI_RGB || (header.biCompression == BI_RLE8 && header.biBitCount == 8));
        if (isPossible)
        {
            return ToBitmapFile(data.subspan(place));
        }
    }
    return {};
}

// In a description, the one of the document can also be recorded by Windows.
Bytes FindMetafile(std::span<const uint8_t> description)
{
    constexpr size_t kMark = 40; // where a new one says what it is
    const std::string_view text = ToText(description);
    const size_t mark = text.find(" EMF", kMark);
    const size_t begin = mark != text.npos ? mark - kMark : text.find("\x01\0\x09\0\0\x03"sv);
    const auto found = begin < text.size() ? description.subspan(begin) : std::span<const uint8_t>();
    return IsMetafile(found) ? Bytes(found.begin(), found.end()) : Bytes();
}

// How long a JPEG file is that begins here, and how large its picture is. The length is 0 if it does not end.
struct JpegSize
{
    size_t length = 0;
    int width = 0;
    int height = 0;
};

JpegSize MeasureJpeg(std::span<const uint8_t> data) noexcept
{
    constexpr uint8_t kEnd = 0xd9;
    constexpr uint8_t kPixels = 0xda;
    JpegSize size;
    size_t place = 2;
    while (place + 2 <= data.size() && data[place] == 0xff)
    {
        const uint8_t kind = data[place + 1];
        if (kind == kEnd)
        {
            size.length = place + 2;
            return size;
        }
        if (place + 4 > data.size())
        {
            break;
        }
        // The first one of these kinds says how large it is. Three others only look like them.
        if (kind >= 0xc0 && kind <= 0xcf && kind != 0xc4 && kind != 0xc8 && kind != 0xcc && place + 9 <= data.size())
        {
            size.height = AV_RB16(&data[place + 5]);
            size.width = AV_RB16(&data[place + 7]);
        }
        place += 2 + size_t{AV_RB16(&data[place + 2])};
        while (kind == kPixels && place + 2 <= data.size())
        {
            const uint8_t next = data[place + 1];
            const bool isMark = data[place] == 0xff && next != 0 && next != 0xff && (next < 0xd0 || next > 0xd7);
            if (isMark)
            {
                break;
            }
            ++place;
        }
    }
    return size;
}

// CATIA, NX and Creo put a photo of the part somewhere between everything else. The drawings of NX also have the name
// of its maker in them, which is much wider than high, and those of CATIA whatever somebody has inserted.
Bytes FindInPart(AVIOContext* file)
{
    const Bytes data = ReadAll(file);
    const std::string_view text = ToText(data);
    constexpr std::string_view kPhoto = "\xff\xd8\xff\xe0\0\x10JFIF"sv;
    const bool isLast = text.starts_with("V5_CFV2"sv);
    Bytes picture;
    for (size_t place = text.find(kPhoto); place != text.npos; place = text.find(kPhoto, place + 1))
    {
        const auto rest = std::span(data).subspan(place);
        const JpegSize size = MeasureJpeg(rest);
        if (size.length > 0 && size.height > 0 && size.width < 3 * size.height)
        {
            picture.assign(rest.begin(), rest.begin() + static_cast<ptrdiff_t>(size.length));
            if (!isLast)
            {
                break;
            }
        }
    }
    return picture;
}

// SolidWorks until 2014, Inventor, Revit, 3ds Max, Solid Edge, older versions of NX, and Publisher store their files
// like the old versions of Office.
Bytes FindInStorage(AVIOContext* file)
{
    const StorageFile storage(ReadAll(file));
    if (const std::optional<StorageFile> pictures = storage.Open(L"images")) // NX
    {
        Bytes photo = pictures->Read(L"preview");
        if (MeasureJpeg(photo).length > 0)
        {
            return photo;
        }
    }
    if (const std::optional<StorageFile> pictures = storage.Open(L"PreviewData")) // Vectric
    {
        for (const wchar_t* const name : {L"Preview3D_GIF", L"Preview2D_GIF"})
        {
            if (Bytes picture = pictures->Read(name); !picture.empty())
            {
                return picture;
            }
        }
    }
    Bytes bitmap;
    Bytes metafile;
    for (const std::wstring& name : storage.Names())
    {
        const bool isDescription = name.starts_with(L'\5');
        const bool isBitmap = isDescription || name == L"Preview"; // SolidWorks before it had the other one
        if (!isBitmap && name != L"PreviewPNG" && name != L"RevitPreview4.0")
        {
            continue;
        }
        const Bytes content = storage.Read(name);
        if (Bytes picture = FindPng(content, Which::First); !picture.empty())
        {
            return picture;
        }
        bitmap = bitmap.empty() && isBitmap ? FindBitmap(content) : std::move(bitmap);
        metafile = metafile.empty() && isDescription ? FindMetafile(content) : std::move(metafile);
    }
    return bitmap.empty() ? metafile : bitmap;
}

// Since 2015, SolidWorks has a storage of its own. Every piece has a header like in an archive, and its name with the
// two halves of every letter exchanged.
Bytes FindInSolidWorks(AVIOContext* file)
{
    constexpr std::string_view kName = "\x05\x27\x56\x67\x96\x56\x77\x05\xe4\x74"sv; // PreviewPNG
    constexpr size_t kHeader = 16; // the checksum, two lengths and the one of the name
    const Bytes data = ReadAll(file);
    const std::string_view text = ToText(data);
    for (size_t place = text.find(kName, kHeader); place != text.npos; place = text.find(kName, place + 1))
    {
        const uint32_t packed = AV_RL32(&data[place - 12]);
        const size_t begin = place + kName.size();
        if (AV_RL32(&data[place - 4]) == kName.size() && packed <= data.size() - begin)
        {
            // There are also pieces that only look like one.
            Bytes picture = Unpack(std::span(data).subspan(begin, packed), AV_RL32(&data[place - 8]), -MAX_WBITS);
            if (LengthOfPng(picture) != 0)
            {
                return picture;
            }
        }
    }
    return {};
}

// Rhino stores a bitmap without its header, packed or as it is.
Bytes FindInRhino(AVIOContext* file)
{
    constexpr int64_t kEnough = 32 * 1024 * 1024;
    constexpr std::string_view kPicture = "\x25\x80\0\x20"sv;
    constexpr size_t kVersion = 24;
    constexpr int kLongNumbers = 50; // since version 5
    constexpr size_t kBitmapHeader = sizeof(BITMAPINFOHEADER);
    const Bytes data = Read(file, 0, kEnough);
    const std::string_view text = ToText(data);
    const std::string_view number = text.substr(std::min(text.find_first_not_of(' ', kVersion), text.size()), 8);
    int version = 0;
    std::from_chars(number.data(), number.data() + number.size(), version);
    const size_t length = version >= kLongNumbers ? 8 : 4;
    const size_t header = text.find(kPicture) + kPicture.size() + length;
    // Behind the header there are the length, a checksum, and whether it is packed. If so, another header follows.
    const size_t about = header + kBitmapHeader;
    constexpr size_t kAbout = 9;
    if (text.find(kPicture) == text.npos || about + kAbout > data.size())
    {
        return {};
    }
    const size_t size = AV_RL32(&data[about]);
    const bool isPacked = data[about + kAbout - 1] != 0;
    const size_t begin = about + kAbout + (isPacked ? 4 + length : 0);
    const auto rest = std::span(data).subspan(std::min(begin, data.size()));
    const Bytes pixels = isPacked              ? Unpack(rest, size, MAX_WBITS)
                         : size <= rest.size() ? Bytes(rest.begin(), rest.begin() + static_cast<ptrdiff_t>(size))
                                               : Bytes();
    Bytes bitmap(data.begin() + static_cast<ptrdiff_t>(header),
                 data.begin() + static_cast<ptrdiff_t>(header + kBitmapHeader));
    bitmap.insert(bitmap.end(), pixels.begin(), pixels.end());
    return pixels.empty() ? Bytes() : ToBitmapFile(bitmap);
}

// The beginning of something that was packed in one of two ways. As much of it as was not damaged.
Bytes UnpackBeginning(std::span<const uint8_t> packed)
{
    constexpr size_t kEnough = 4 * 1024 * 1024;
    Bytes data(kEnough);
    size_t length = 0;
    if (packed[0] == 0x1f)
    {
        z_stream stream{};
        THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK);
        const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
        stream.next_in = const_cast<uint8_t*>(packed.data());
        stream.avail_in = static_cast<uInt>(packed.size());
        stream.next_out = data.data();
        stream.avail_out = static_cast<uInt>(data.size());
        inflate(&stream, Z_SYNC_FLUSH);
        length = data.size() - stream.avail_out;
    }
    else
    {
        const std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> context(ZSTD_createDCtx(), ZSTD_freeDCtx);
        THROW_IF_NULL_ALLOC(context);
        ZSTD_inBuffer from{packed.data(), packed.size(), 0};
        ZSTD_outBuffer to{data.data(), data.size(), 0};
        while (from.pos < from.size && to.pos < to.size)
        {
            if (ZSTD_isError(ZSTD_decompressStream(context.get(), &to, &from)))
            {
                break;
            }
        }
        length = to.pos;
    }
    data.resize(length);
    return data;
}

// Blender writes blocks of memory. One of the first is a picture, with the lowest row first.
Bytes FindInBlender(AVIOContext* file)
{
    constexpr int64_t kEnough = 4 * 1024 * 1024;
    constexpr int kLongestSide = 1024;
    Bytes data = Read(file, 0, kEnough);
    if (!data.empty() && data[0] != 'B')
    {
        data = UnpackBeginning(data);
    }
    if (data.size() < 32 || !ToText(data).starts_with("BLENDER"))
    {
        return {};
    }
    // Since version 5, there is a longer header, and all lengths have 64 bits. Before, this was the size of an address.
    const bool isNew = data[7] == '1';
    const size_t block = isNew ? 32 : data[7] == '-' ? 24 : 20;
    for (size_t place = isNew ? 17 : 12; place + block + 8 <= data.size();)
    {
        const uint64_t length = isNew ? AV_RL64(&data[place + 16]) : AV_RL32(&data[place + 4]);
        if (AV_RL32(&data[place]) == MKTAG('T', 'E', 'S', 'T'))
        {
            const auto width = static_cast<int>(AV_RL32(&data[place + block]));
            const auto height = static_cast<int>(AV_RL32(&data[place + block + 4]));
            const size_t begin = place + block + 8;
            if (width <= 0 || height <= 0 || width > kLongestSide || height > kLongestSide ||
                size_t{4} * width * height > data.size() - begin)
            {
                break;
            }
            const BITMAPINFOHEADER header{
                .biSize = sizeof(header), .biWidth = width, .biHeight = height, .biPlanes = 1, .biBitCount = 32};
            Bytes bitmap(sizeof(header));
            memcpy(bitmap.data(), &header, sizeof(header));
            for (size_t i = 0; i < size_t{4} * width * height; i += 4)
            {
                const uint8_t* const pixel = &data[begin + i];
                bitmap.insert(bitmap.end(), {pixel[2], pixel[1], pixel[0], pixel[3]});
            }
            return ToBitmapFile(bitmap);
        }
        if (length > data.size() - place)
        {
            break;
        }
        place += block + static_cast<size_t>(length);
    }
    return {};
}

// The instructions for a 3D printer are a text, and pictures of the model are in its remarks.
Bytes FindInInstructions(AVIOContext* file)
{
    constexpr int64_t kEnough = 4 * 1024 * 1024;
    constexpr std::string_view kBegin = " begin ";
    const Bytes data = Read(file, 0, kEnough);
    const std::string_view text = ToText(data);
    std::string_view found;
    int64_t most = 0;
    for (size_t place = text.find(kBegin); place != text.npos; place = text.find(kBegin, place + 1))
    {
        const size_t line = text.rfind('\n', place) + 1; // 0 in the first one
        const std::string_view name = text.substr(line, place - line);
        const std::string_view numbers = Between(text, place + kBegin.size(), "\n");
        const size_t sign = numbers.find_first_of("x* ");
        int64_t width = 0;
        int64_t height = 0;
        std::from_chars(numbers.data(), numbers.data() + numbers.size(), width);
        if (sign != numbers.npos)
        {
            std::from_chars(numbers.data() + sign + 1, numbers.data() + numbers.size(), height);
        }
        const bool isPicture =
            name.starts_with(';') && (Contains(name, "thumbnail") || Contains(name, "png") || Contains(name, "jpg"));
        const size_t begin = text.find('\n', place);
        if (isPicture && begin != text.npos && width * height > most)
        {
            most = width * height;
            found = Between(text, begin, " end");
            found = found.substr(0, found.rfind('\n'));
        }
    }
    return FromBase64(found);
}

// --- Printers -------------------------------------------------------------------------------------------------------

// Newer printers by Prusa get their instructions packed, in blocks that say what they are. See
// https://github.com/prusa3d/libbgcode/blob/main/doc/specifications.md.
Bytes FindInPackedInstructions(AVIOContext* file)
{
    constexpr int64_t kEnough = 8 * 1024 * 1024;
    constexpr int kPicture = 5;
    constexpr int kQoi = 2; // the one that the display of the printer needs, and Windows does not know
    const Bytes data = Read(file, 0, kEnough);
    const size_t sum = data.size() > 10 && AV_RL16(&data[8]) != 0 ? 4 : 0;
    std::span<const uint8_t> best;
    int64_t most = 0;
    for (size_t place = 10; place + 18 <= data.size();)
    {
        const int kind = AV_RL16(&data[place]);
        const bool isPacked = AV_RL16(&data[place + 2]) != 0;
        const size_t parameters = place + (isPacked ? 12 : 8);
        const size_t length = AV_RL32(&data[parameters - 4]);
        const size_t begin = parameters + (kind == kPicture ? 6 : 2);
        if (length > data.size() - begin)
        {
            break;
        }
        const int64_t pixels = int64_t{AV_RL16(&data[parameters + 2])} * AV_RL16(&data[parameters + 4]);
        const int64_t worth = AV_RL16(&data[parameters]) == kQoi ? 1 : pixels + 1;
        if (kind == kPicture && !isPacked && worth > most)
        {
            most = worth;
            best = std::span(data).subspan(begin, length);
        }
        place = begin + length + sum;
    }
    return {best.begin(), best.end()};
}

// Displays of printers get two bytes for every pixel: five bits for red, six for green, and five for blue.
Bytes FromShortPixels(std::span<const uint16_t> pixels, int width, int height)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, pixels.size() != size_t{1} * width * height);
    const BITMAPINFOHEADER header{
        .biSize = sizeof(header), .biWidth = width, .biHeight = -height, .biPlanes = 1, .biBitCount = 32};
    Bytes bitmap(sizeof(header));
    memcpy(bitmap.data(), &header, sizeof(header));
    bitmap.reserve(bitmap.size() + 4 * pixels.size());
    for (const uint16_t pixel : pixels)
    {
        const auto wider = [](int value, int bits) {
            return static_cast<uint8_t>(value << (8 - bits) | value >> (2 * bits - 8));
        };
        const std::array<uint8_t, 4> channels = {wider(pixel & 0x1f, 5), wider(pixel >> 5 & 0x3f, 6),
                                                 wider(pixel >> 11, 5), 255};
        bitmap.insert(bitmap.end(), channels.begin(), channels.end());
    }
    return ToBitmapFile(bitmap);
}

constexpr uint32_t kLongestPreview = 2048;

// Printers with resin whose layers were made with ChiTuBox. The fifth bit of green says that the pixel is repeated.
Bytes FindInChituBox(AVIOContext* file)
{
    constexpr int64_t kEnough = 16 * 1024 * 1024;
    constexpr uint16_t kRepeated = 0x20;
    const Bytes data = Read(file, 0, kEnough);
    const size_t place = data.size() > 0x40 ? AV_RL32(&data[0x3c]) : 0;
    if (place == 0 || place + 16 > data.size())
    {
        return {};
    }
    const uint32_t width = AV_RL32(&data[place]);
    const uint32_t height = AV_RL32(&data[place + 4]);
    const size_t begin = AV_RL32(&data[place + 8]);
    const size_t length = AV_RL32(&data[place + 12]);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, width == 0 || height == 0 || width > kLongestPreview ||
                                           height > kLongestPreview || begin > data.size() ||
                                           length > data.size() - begin);
    std::vector<uint16_t> pixels;
    const size_t count = size_t{width} * height;
    for (size_t i = begin; i + 2 <= begin + length && pixels.size() < count; i += 2)
    {
        const uint16_t pixel = AV_RL16(&data[i]);
        size_t times = 1;
        if ((pixel & kRepeated) != 0 && i + 4 <= begin + length)
        {
            i += 2;
            times += AV_RL16(&data[i]) & 0xfff;
        }
        pixels.insert(pixels.end(), std::min(times, count - pixels.size()), pixel & ~kRepeated);
    }
    pixels.resize(count);
    return FromShortPixels(pixels, static_cast<int>(width), static_cast<int>(height));
}

// Those by Elegoo. The larger one of two pictures is always at the same place.
Bytes FindInElegoo(AVIOContext* file)
{
    constexpr int kSide = 290;
    constexpr int64_t kPlace = 194 + 2 * 116 * 116 + 2;
    const Bytes data = Read(file, kPlace, 2 * kSide * kSide);
    std::vector<uint16_t> pixels(data.size() / 2);
    for (size_t i = 0; i < pixels.size(); ++i)
    {
        pixels[i] = AV_RB16(&data[2 * i]);
    }
    return FromShortPixels(pixels, kSide, kSide);
}

// Those by Anycubic
Bytes FindInAnycubic(AVIOContext* file)
{
    constexpr int64_t kEnough = 4 * 1024 * 1024;
    constexpr size_t kHeader = 28;
    const Bytes data = Read(file, 0, kEnough);
    const size_t place = ToText(data).find("PREVIEW\0\0\0\0\0"sv);
    if (place == std::string_view::npos || place + kHeader > data.size())
    {
        return {};
    }
    const uint32_t width = AV_RL32(&data[place + 16]);
    const uint32_t height = AV_RL32(&data[place + 24]);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, width == 0 || height == 0 || width > kLongestPreview ||
                                           height > kLongestPreview ||
                                           size_t{2} * width * height > data.size() - place - kHeader);
    std::vector<uint16_t> pixels(size_t{width} * height);
    for (size_t i = 0; i < pixels.size(); ++i)
    {
        pixels[i] = AV_RL16(&data[place + kHeader + 2 * i]);
    }
    return FromShortPixels(pixels, static_cast<int>(width), static_cast<int>(height));
}

// What a laser is to cut or engrave, made with LightBurn
Bytes FindInLightBurn(AVIOContext* file)
{
    constexpr std::string_view kBegin = "<Thumbnail Source=\"";
    const Bytes data = ReadAll(file);
    const std::string_view text = ToText(data);
    const size_t place = text.find(kBegin);
    return place == text.npos ? Bytes() : FromBase64(Between(text, place + kBegin.size(), "\""));
}

// --- Databases ------------------------------------------------------------------------------------------------------

// A number whose length is not fixed. Moves the place behind it.
uint64_t ReadNumber(std::span<const uint8_t> data, size_t& place)
{
    uint64_t number = 0;
    for (int i = 0; i < 9 && place < data.size(); ++i)
    {
        const uint8_t byte = data[place++];
        number = number << 7 | (byte & 0x7f);
        if ((byte & 0x80) == 0)
        {
            break;
        }
    }
    return number;
}

// Clip Studio Paint and older versions of Sketch use the format of SQLite. What does not fit into a page goes on in
// others, and every one begins with the number of the next. See https://www.sqlite.org/fileformat2.html.
Bytes FindInDatabase(AVIOContext* file)
{
    constexpr uint8_t kRows = 0x0d;
    constexpr size_t kFirstHeader = 100;
    const Bytes data = ReadAll(file);
    const size_t begin = ToText(data).find("SQLite format 3\0"sv);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, begin == std::string_view::npos || data.size() - begin < 2 * kFirstHeader);
    const std::span<const uint8_t> base = std::span(data).subspan(begin);
    const size_t pageSize = AV_RB16(&base[16]) == 1 ? 65536 : AV_RB16(&base[16]);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, pageSize < 512 || base[20] > 64);
    const size_t usable = pageSize - base[20];
    const std::string_view text = ToText(base);
    for (size_t place = text.find(kPngBeginning); place != text.npos; place = text.find(kPngBeginning, place + 1))
    {
        const size_t page = place / pageSize * pageSize;
        const size_t header = page + (page == 0 ? kFirstHeader : 0);
        size_t end = page + usable; // of what is in this page
        size_t next = page;         // where the number of the next one is
        if (page + pageSize > base.size())
        {
            break;
        }
        if (base[header] == kRows)
        {
            // The row that begins closest before the picture is the one it belongs to.
            size_t row = 0;
            const size_t rows = AV_RB16(&base[header + 3]);
            for (size_t i = 0; i < rows && header + 10 + 2 * i <= page + usable; ++i)
            {
                const size_t each = page + AV_RB16(&base[header + 8 + 2 * i]);
                row = each <= place ? std::max(row, each) : row;
            }
            const uint64_t length = ReadNumber(base, row);
            ReadNumber(base, row);
            const uint64_t most = usable - 35;
            const uint64_t least = (usable - 12) * 32 / 255 - 23;
            const uint64_t rest = least + (length - least) % (usable - 4);
            const uint64_t here = length <= most ? length : rest <= most ? rest : least;
            end = row + static_cast<size_t>(here);
            next = length <= most ? 0 : end;
        }
        if (end <= place || end > page + usable)
        {
            continue;
        }
        Bytes picture(base.begin() + static_cast<ptrdiff_t>(place), base.begin() + static_cast<ptrdiff_t>(end));
        while (next != 0 && next + 4 <= base.size() && picture.size() < base.size())
        {
            const size_t following = (size_t{AV_RB32(&base[next])} - 1) * pageSize;
            if (AV_RB32(&base[next]) == 0 || following >= base.size() || base.size() - following < usable)
            {
                break;
            }
            picture.insert(picture.end(), base.begin() + static_cast<ptrdiff_t>(following) + 4,
                           base.begin() + static_cast<ptrdiff_t>(following + usable));
            next = following;
        }
        if (const size_t length = LengthOfPng(picture))
        {
            picture.resize(length);
            return picture;
        }
    }
    return {};
}

// --- Books ----------------------------------------------------------------------------------------------------------

// Those for the Kindle are a list of pieces. The first one describes the book, and every picture is one of its own.
Bytes FindInKindle(AVIOContext* file)
{
    constexpr size_t kList = 78;
    constexpr size_t kEntry = 8;
    const Bytes header = Read(file, 0, kList + kEntry * UINT16_MAX);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, header.size() < kList);
    const size_t count = std::min<size_t>(AV_RB16(&header[76]), (header.size() - kList) / kEntry);
    const auto beginOf = [&](size_t piece) {
        return piece < count ? int64_t{AV_RB32(&header[kList + kEntry * piece])} : avio_size(file);
    };
    const auto read = [&](size_t piece) {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, piece >= count);
        return Read(file, beginOf(piece), std::min(beginOf(piece + 1) - beginOf(piece), kLargestFile));
    };
    constexpr size_t kShortest = 112;
    const Bytes description = read(0);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, description.size() < kShortest);
    const size_t firstPicture = AV_RB32(&description[108]);

    // The number of the cover is in another list behind the header. Old books do not have it, but begin with the cover.
    constexpr uint32_t kCover = 201;
    size_t cover = 0;
    const std::string_view text = ToText(description);
    size_t place = 16 + size_t{AV_RB32(&description[20])};
    for (place = text.substr(std::min(place, text.size())).starts_with("EXTH") ? place + 12 : text.size();
         place + 12 <= text.size();)
    {
        const uint32_t length = AV_RB32(&description[place + 4]);
        const uint32_t number = AV_RB32(&description[place + 8]);
        if (length < 8 || length > text.size() - place)
        {
            break;
        }
        cover = AV_RB32(&description[place]) == kCover && number < count ? number : cover;
        place += length;
    }
    return read(firstPicture + cover);
}

// A FictionBook is one text, with everything in it.
Bytes FindInFictionBook(AVIOContext* file)
{
    const Bytes data = ReadAll(file);
    std::string_view text = ToText(data);
    std::string_view cover;
    bool isCover = false;
    for (std::string_view tag = NextTag(text); !tag.empty(); tag = NextTag(text))
    {
        const std::string_view name = NameOf(tag);
        isCover = name == "coverpage" || (isCover && !tag.starts_with('/'));
        if (name == "image" && isCover && cover.empty())
        {
            for (const std::string_view attribute : {"l:href", "xlink:href", "href"})
            {
                cover = cover.empty() ? AttributeOf(tag, attribute) : cover;
            }
            cover.remove_prefix(cover.starts_with('#') ? 1 : 0);
        }
        // Without a cover, the first picture has to do.
        const bool isPicture = name == "binary" && AttributeOf(tag, "content-type").starts_with("image/");
        if (isPicture && (cover.empty() || AttributeOf(tag, "id") == cover))
        {
            return FromBase64(Between(text, 0, "<"));
        }
    }
    return {};
}

// --- All of them ----------------------------------------------------------------------------------------------------

Bytes FindInAffinity(AVIOContext* file)
{
    constexpr int64_t kEnough = 8 * 1024 * 1024; // The picture is near the end.
    return FindPng(Read(file, std::max<int64_t>(avio_size(file) - kEnough, 0), kEnough), Which::Last);
}

Bytes FindInSketchUp(AVIOContext* file)
{
    constexpr int64_t kEnough = 4 * 1024 * 1024;
    return FindPng(Read(file, 0, kEnough), Which::First);
}

// Machines for the home that cut paper and vinyl. Silhouette stores a PNG file, and Brother a small bitmap.
Bytes FindInCutter(AVIOContext* file)
{
    const Bytes data = ReadAll(file);
    if (Bytes picture = FindPng(data, Which::First); !picture.empty())
    {
        return picture;
    }
    const std::string_view text = ToText(data);
    for (size_t place = text.find("BM"sv); place != text.npos; place = text.find("BM"sv, place + 1))
    {
        constexpr size_t kHead = 54;
        const size_t length = place + kHead < data.size() ? AV_RL32(&data[place + 2]) : 0;
        if (length > kHead && length <= data.size() - place && AV_RL32(&data[place + 14]) == 40)
        {
            const auto begin = data.begin() + static_cast<ptrdiff_t>(place);
            return {begin, begin + static_cast<ptrdiff_t>(length)};
        }
    }
    return {};
}

// Projects for the lasers of xTool are a text with a picture in it.
Bytes FindInLaserProject(AVIOContext* file)
{
    const Bytes data = ReadAll(file);
    const std::string_view text = ToText(data);
    const size_t cover = text.find("\"cover\":\"data:image/"sv);
    const size_t begin = cover == text.npos ? cover : text.find(";base64,"sv, cover);
    return begin == text.npos ? Bytes() : FromBase64(Between(text, begin + 8, "\""));
}

Bytes FindInPaintNet(AVIOContext* file)
{
    constexpr int64_t kEnough = 4 * 1024 * 1024;
    const Bytes data = Read(file, 0, kEnough);
    const std::string_view text = ToText(data);
    const size_t place = text.find(" png=\"");
    return place == text.npos ? Bytes() : FromBase64(Between(text, place + 6, "\""));
}

struct Kind
{
    std::string_view beginning;
    size_t position;
    Bytes (*find)(AVIOContext* file);
    std::string_view soon = {}; // what has to follow somewhere in what is read
};
constexpr int64_t kBeginning = 1024;

constexpr Kind kKinds[] = {
    {"PK\3\4"sv, 0, FindInArchive},
    {"Cr24"sv, 0, FindInChromeExtension},
    {"AC10"sv, 0, FindInAutoCad},
    {"(DWF V06."sv, 0, FindInDesignWebFormat},
    {"\x06\x06\xed\xf5\xd8\x1d\x46\xe5"sv, 0, FindInDesign},
    {"\xc5\xd0\xd3\xc6"sv, 0, FindInPostScript},
    {"%!PS"sv, 0, FindInPostScript},
    {"\0\xffKA"sv, 0, FindInAffinity},
    {"\xff\xfe\xff\x0eS\0k\0e\0t\0c\0h\0U\0p\0"sv, 0, FindInSketchUp},
    {"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1"sv, 0, FindInStorage},
    {"\0\0\0\4"sv, 4, FindInSolidWorks, "\x14\0\6\0\x08\0"sv},
    {"V5_CFV2"sv, 0, FindInPart},  // CATIA
    {"SPLMSSTR"sv, 0, FindInPart}, // NX
    {"#UGC:2"sv, 0, FindInPart},   // Creo
    {"CSFCHUNK"sv, 0, FindInDatabase},
    {"SQLite format 3\0"sv, 0, FindInDatabase},
    {"PDN3"sv, 0, FindInPaintNet},
    {"silhouette"sv, 0, FindInCutter},
    {"#FCM"sv, 0, FindInCutter},
    {"#VCM"sv, 0, FindInCutter},
    {"{\"canvasId\""sv, 0, FindInLaserProject},
    {"Paint Shop Pro Image File"sv, 0, FindInPaintShop},
    {"CDR"sv, 8, FindInCorel},
    {"CDr"sv, 8, FindInCorel},
    {"3D Geometry File Format"sv, 0, FindInRhino},
    {"BLENDER"sv, 0, FindInBlender},
    {"\x28\xb5\x2f\xfd"sv, 0, FindInBlender},
    {"\x1f\x8b\x08"sv, 0, FindInBlender},
    {"GCDE"sv, 0, FindInPackedInstructions},
    {"\x19\0\xfd\x12"sv, 0, FindInChituBox},
    {"\x86\0\xfd\x12"sv, 0, FindInChituBox},
    {"\6\1\xfd\x12"sv, 0, FindInChituBox},
    {"\7\0\0\0DLP\0"sv, 4, FindInElegoo},
    {"ANYCUBIC\0\0\0\0"sv, 0, FindInAnycubic},
    {"<?xml"sv, 0, FindInLightBurn, "<LightBurnProject"sv},
    {"<LightBurnProject"sv, 0, FindInLightBurn},
    {"BOOKMOBI"sv, 60, FindInKindle},
    {"<?xml"sv, 0, FindInFictionBook, "<FictionBook"sv},
    {"\xef\xbb\xbf<?xml"sv, 0, FindInFictionBook, "<FictionBook"sv},
    {"Rar!"sv, 0, ReadFirstPage},
    {"7z\xbc\xaf\x27\x1c"sv, 0, ReadFirstPage},
    {"ustar"sv, 257, ReadFirstPage},
};

// Some of them have been recorded by Windows, which others cannot read.
std::unique_ptr<PictureReader> OpenFound(const Bytes& picture)
{
    return IsMetafile(picture) ? OpenMetafile(picture, true) : OpenPicture(picture);
}

// Some apps consist of several archives in another one. Null if it is something else.
std::unique_ptr<PictureReader> OpenIconOfApp(const ZipFile& archive)
{
    if (HasApp(archive))
    {
        return OpenAppIcon(archive);
    }
    for (const std::string_view name : {"base.apk"sv, "universal.apk"sv, "splits/base-master.apk"sv})
    {
        const ZipFile::Entry* const entry = archive.Find("icon.png") ? nullptr : archive.Find(name);
        if (entry)
        {
            const Bytes data = archive.Extract(*entry);
            return OpenAppIcon(*InnerZipFile(data));
        }
    }
    return nullptr;
}

constexpr uint16_t kFirstDay = 1 << 5 | 1; // of 1980, if a program does not say when it was

// Office can put a picture of the first page into a document, and says that everything in it is from the first day.
// Other programs leave the picture as it is when they change the document, or put an empty one there. Null if the
// picture says nothing.
std::unique_ptr<PictureReader> FindPictureOfOffice(const ZipFile& archive)
{
    const ZipFile::Entry* const entry = archive.Find("docProps/thumbnail.jpeg");
    const bool isUnchanged =
        std::ranges::all_of(archive.Entries(), [](const ZipFile::Entry& each) { return each.date == kFirstDay; });
    if (!entry || !isUnchanged)
    {
        return nullptr;
    }
    auto reader = OpenPicture(archive.Extract(*entry));
    constexpr int kEnough = 64;
    constexpr uint8_t kNearlyWhite = 245;
    const bool isEmpty =
        std::ranges::all_of(reader->Decode(kEnough).pixels, [](uint8_t value) { return value > kNearlyWhite; });
    return isEmpty ? nullptr : std::move(reader);
}

// LibreOffice always does so, and everything in the document has the same time.
std::unique_ptr<PictureReader> FindPictureOfOdf(const ZipFile& archive)
{
    const ZipFile::Entry* const picture = archive.Find("Thumbnails/thumbnail.png");
    const ZipFile::Entry* const content = archive.Find("content.xml");
    const bool isUnchanged = picture && content && picture->date > kFirstDay && picture->date == content->date &&
                             picture->time == content->time;
    return isUnchanged ? OpenPicture(archive.Extract(*picture)) : nullptr;
}

// Texts, tables, presentations and drawings. Null if it is something else, or nobody can read it.
std::unique_ptr<PictureReader> OpenDocument(const ZipFile& archive, int size)
{
    std::unique_ptr<PictureReader> picture;
    try
    {
        // They are exact, but have 256 pixels at most.
        picture = IsOdfFile(archive) ? FindPictureOfOdf(archive) : FindPictureOfOffice(archive);
        if (picture && size <= std::max(picture->Width(), picture->Height()))
        {
            return picture;
        }
        auto page = IsWordFile(archive)         ? OpenWordFile(archive)
                    : IsWorkbook(archive)       ? OpenWorkbook(archive)
                    : IsBinaryWorkbook(archive) ? OpenBinaryWorkbook(archive)
                    : IsPresentation(archive)   ? OpenPresentation(archive)
                    : IsDiagram(archive)        ? OpenDiagram(archive)
                    : IsOdfFile(archive)        ? OpenOdfFile(archive)
                                                : nullptr;
        if (page)
        {
            return page;
        }
    }
    CATCH_LOG(); // Some have a small picture of it.
    return picture;
}

// The same for those of the last century
std::unique_ptr<PictureReader> OpenOldDocument(const StorageFile& storage)
{
    try
    {
        return IsOldWordFile(storage)       ? OpenOldWordFile(storage)
               : IsOldWorkbook(storage)     ? OpenOldWorkbook(storage)
               : IsOldPresentation(storage) ? OpenOldPresentation(storage)
                                            : nullptr;
    }
    CATCH_LOG(); // Some have a small picture as well.
    return nullptr;
}

// Hancom Office stores a picture of every document, and its first words. Other programs leave the picture out, or put
// an empty one there. Null if there is neither of both.
std::unique_ptr<PictureReader> OpenHancom(const Bytes& picture, std::wstring_view text)
{
    constexpr size_t kEmpty = 200;
    constexpr size_t kSmallest = 1000;
    auto page = picture.size() < kSmallest ? OpenPlainText(text) : nullptr;
    return page || picture.size() < kEmpty ? std::move(page) : OpenPicture(picture);
}

std::unique_ptr<PictureReader> OpenHancom(const ZipFile& archive)
{
    const auto read = [&](std::string_view name) {
        const ZipFile::Entry* const entry = archive.Find(name);
        return entry ? archive.Extract(*entry) : Bytes();
    };
    const std::string text(ToText(read("Preview/PrvText.txt")));
    return OpenHancom(read("Preview/PrvImage.png"), ToWide(text.c_str()));
}

std::unique_ptr<PictureReader> OpenHancom(const StorageFile& storage)
{
    const Bytes text = storage.Read(L"PrvText");
    std::wstring letters(text.size() / sizeof(wchar_t), L'\0');
    memcpy(letters.data(), text.data(), letters.size() * sizeof(wchar_t));
    return OpenHancom(storage.Read(L"PrvImage"), letters);
}

std::unique_ptr<PictureReader> OpenModel(Model model)
{
    return std::make_unique<ModelReader>(std::move(model));
}

// Some have a licence in front of everything else, or many words about how they were made.
bool BeginsWithRemarks(std::string_view beginning) noexcept
{
    constexpr std::array kRemarks = {"G04"sv, "\x1b%-12345X@PJL"sv}; // of boards, and of jobs for printers
    return HasOnlyRemarks(beginning) ||
           std::ranges::any_of(kRemarks, [&](std::string_view each) { return beginning.starts_with(each); });
}

} // namespace

std::unique_ptr<PictureReader> OpenPainting(InputStream& input)
{
    const ZipFile archive(input.Context());
    for (const std::string_view name : {"mergedimage.png", "preview.png", "Thumbnails/thumbnail.png"}) // the best first
    {
        if (const ZipFile::Entry* entry = archive.Find(name))
        {
            return OpenPicture(archive.Extract(*entry));
        }
    }
    THROW_HR(WINCODEC_ERR_BADIMAGE);
}

std::unique_ptr<PictureReader> OpenPreview(InputStream& input, const wchar_t* name, int size)
{
    Bytes beginning = Read(input.Context(), 0, kBeginning);
    if (BeginsWithRemarks(ToText(beginning)))
    {
        constexpr int64_t kLongBeginning = 65'536;
        beginning = Read(input.Context(), 0, kLongBeginning);
    }
    if (IsDxf(beginning))
    {
        return OpenDxf(ReadAll(input.Context()));
    }
    if (auto scan = ReadSplats(input, name))
    {
        return std::make_unique<SplatReader>(std::move(*scan));
    }
    if (auto cloud = ReadCloud(input, name))
    {
        return OpenModel(std::move(*cloud));
    }
    if (auto model = ReadModel(input))
    {
        return OpenModel(std::move(*model));
    }
    if (IsGerber(beginning))
    {
        return OpenGerber(ReadAll(input.Context()), name);
    }
    if (IsDrillFile(beginning))
    {
        return OpenDrillFile(ReadAll(input.Context()));
    }
    if (IsToolPath(beginning, name))
    {
        const Bytes picture = FindInInstructions(input.Context());
        return picture.empty() ? OpenToolPath(ReadAll(input.Context())) : OpenPicture(picture);
    }
    if (IsBrush(beginning, name))
    {
        return OpenBrushes(ReadAll(input.Context()), name);
    }
    if (IsEagleFile(beginning))
    {
        return OpenEagleFile(ReadAll(input.Context()));
    }
    if (IsKicadFile(beginning))
    {
        return OpenKicadFile(ReadAll(input.Context()));
    }
    if (IsGameTexture(beginning))
    {
        return OpenGameTexture(ReadAll(input.Context()));
    }
    if (IsDjvu(beginning))
    {
        return OpenDjvu(input.Context());
    }
    if (IsWebFont(beginning))
    {
        return OpenWebFont(ReadAll(input.Context()));
    }
    if (IsUnrealAsset(beginning))
    {
        constexpr int64_t kEnough = 32 * 1024 * 1024; // What is behind that are the things themselves.
        return OpenUnrealAsset(Read(input.Context(), 0, kEnough));
    }
    if (IsUnityPackage(beginning))
    {
        return OpenUnityPackage(input.Context());
    }
    if (IsSprite(beginning))
    {
        return OpenSprite(ReadAll(input.Context()));
    }
    if (IsMacIcon(beginning))
    {
        return OpenMacIcon(ReadAll(input.Context()));
    }
    if (const uint32_t place = FindGameIcon(beginning))
    {
        return OpenGameIcon(Read(input.Context(), place, kGameIconSize));
    }
    if (IsConsoleGame(beginning))
    {
        return OpenConsoleGame(input.Context());
    }
    if (IsLaserJob(beginning))
    {
        return OpenLaserJob(ReadAll(input.Context()));
    }
    if (IsPlot(beginning))
    {
        return OpenPlot(ReadAll(input.Context()));
    }
    if (IsTrack(beginning, name))
    {
        return OpenTrack(ReadAll(input.Context()));
    }
    if (IsAtlas(beginning))
    {
        return OpenAtlas(ReadAll(input.Context()));
    }
    if (IsMolecule(beginning))
    {
        return OpenMolecule(ReadAll(input.Context()));
    }
    if (IsRichText(beginning))
    {
        return OpenRichText(ReadAll(input.Context()));
    }
    if (IsFlatOdfFile(beginning))
    {
        return OpenFlatOdfFile(ReadAll(input.Context()));
    }
    if (IsInvoice(beginning))
    {
        return OpenInvoice(ReadAll(input.Context()));
    }
    if (IsMarkdown(beginning, name))
    {
        return OpenMarkdown(ReadAll(input.Context()));
    }
    if (IsNotebook(beginning))
    {
        return OpenNotebook(ReadAll(input.Context()));
    }
    if (IsMindMap(beginning))
    {
        return OpenMindMap(ReadAll(input.Context()));
    }
    if (IsGraphModel(beginning))
    {
        return OpenGraphModel(ReadAll(input.Context()));
    }
    if (IsWhiteboard(beginning))
    {
        return OpenWhiteboard(ReadAll(input.Context()));
    }
    if (IsProcessMap(beginning))
    {
        return OpenProcessMap(ReadAll(input.Context()));
    }
    if (IsGraphMl(beginning))
    {
        return OpenGraphMl(ReadAll(input.Context()));
    }
    if (IsMail(beginning, name))
    {
        return OpenMail(ReadAll(input.Context()));
    }
    if (IsCard(beginning))
    {
        return OpenCard(ReadAll(input.Context()));
    }
    if (IsEmbroidery(beginning, name))
    {
        return OpenEmbroidery(ReadAll(input.Context()), name);
    }
    avio_seek(input.Context(), 0, SEEK_SET); // for others, if it is a film
    const std::string_view text = ToText(beginning);
    const auto kind = std::ranges::find_if(kKinds, [&](const Kind& each) {
        return text.size() > each.position && text.substr(each.position).starts_with(each.beginning) &&
               text.find(each.soon) != text.npos;
    });
    if (kind == std::end(kKinds))
    {
        return nullptr;
    }
    const bool isArchive = kind->find == FindInArchive;
    if (isArchive)
    {
        const ZipFile archive(input.Context());
        if (HasSplats(archive))
        {
            return std::make_unique<SplatReader>(ReadSplats(archive));
        }
        if (auto stage = OpenStage(archive))
        {
            return stage;
        }
        if (auto icon = OpenIconOfApp(archive))
        {
            return icon;
        }
        if (auto icon = OpenIconOfPackage(archive))
        {
            return icon;
        }
        if (auto brushes = OpenBrushes(archive))
        {
            return brushes;
        }
        // Models cannot be printed. There is only a remark about them, and a picture beside it.
        const bool isModel = std::ranges::any_of(archive.Entries(), [](const ZipFile::Entry& entry) {
            return entry.name.find("com.autodesk.dwf.eModel_") != entry.name.npos;
        });
        if (IsPrintedFile(archive) && !isModel)
        {
            try
            {
                return OpenPrintedFile(ReadAll(input.Context()));
            }
            CATCH_LOG(); // Some have a small picture of it.
        }
        if (auto document = OpenDocument(archive, size))
        {
            return document;
        }
        if (auto document = OpenHancom(archive))
        {
            return document;
        }
        const auto map = std::ranges::find_if(archive.Entries(),
                                              [](const ZipFile::Entry& entry) { return entry.name.ends_with(".kml"); });
        if (map != archive.Entries().end() && !HasModel(archive))
        {
            return OpenTrack(archive.Extract(*map));
        }
    }
    if (kind->find == FindInStorage)
    {
        const StorageFile storage(ReadAll(input.Context()));
        if (auto document = OpenOldDocument(storage))
        {
            return document;
        }
        if (auto document = OpenHancom(storage))
        {
            return document;
        }
        if (IsOutlookItem(storage))
        {
            return OpenOutlookItem(storage);
        }
    }
    const Bytes picture = kind->find(input.Context());
    return picture.empty() && isArchive ? OpenModel(ReadModel(ZipFile(input.Context()))) : OpenFound(picture);
}

} // namespace lc
