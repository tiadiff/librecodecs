// Files of other programs with a small picture inside, which are made here. All of these pictures have one colour.

#include "pch.h"

#include "image/picture_formats.h"
#include "image/previews.h"
#include "image/thumbnail_provider.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <zlib.h>

#include <set>

namespace lctest
{
namespace
{

using namespace std::string_literals;

wil::com_ptr<IStream> ToStream(const std::string& data)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);
    return stream;
}

// The colour of the picture in a file. 0 if there is none, or nobody knows the file.
uint32_t ColorOf(const std::string& file)
{
    try
    {
        const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()));
        if (!reader)
        {
            return 0;
        }
        const lc::Picture picture = reader->Decode();
        uint32_t pixel = 0;
        memcpy(&pixel, picture.pixels.data(), sizeof(pixel));
        return pixel & 0xffffff;
    }
    catch (const wil::ResultException&)
    {
        return 0;
    }
}

constexpr uint32_t kRed = 0xff0000;
constexpr uint32_t kGreen = 0x00ff00;
constexpr uint32_t kBlue = 0x0000ff;

template <typename Number>
std::string Bytes(Number number)
{
    return {reinterpret_cast<const char*>(&number), sizeof(number)};
}

std::string Pack(const std::string& data, int bits)
{
    std::string packed(data.size() + 100, '\0');
    z_stream stream{};
    THROW_HR_IF(E_FAIL, deflateInit2(&stream, 9, Z_DEFLATED, bits, 8, Z_DEFAULT_STRATEGY) != Z_OK);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(packed.data());
    stream.avail_out = static_cast<uInt>(packed.size());
    deflate(&stream, Z_FINISH);
    packed.resize(stream.total_out);
    deflateEnd(&stream);
    return packed;
}

// One pixel
std::string MakePng(uint32_t color)
{
    std::string file = "\x89PNG\r\n\x1a\n";
    const auto add = [&](const std::string& content) {
        const auto length = static_cast<uint32_t>(content.size() - 4);
        const auto checksum = static_cast<uint32_t>(
            crc32(0, reinterpret_cast<const Bytef*>(content.data()), static_cast<uInt>(content.size())));
        file += Bytes(_byteswap_ulong(length)) + content + Bytes(_byteswap_ulong(checksum));
    };
    const std::string pixel = {0, static_cast<char>(color >> 16), static_cast<char>(color >> 8),
                               static_cast<char>(color)};
    add("IHDR" + Bytes(_byteswap_ulong(1)) + Bytes(_byteswap_ulong(1)) + "\x08\x02\0\0\0"s);
    add("IDAT" + Pack(pixel, MAX_WBITS));
    add("IEND");
    return file;
}

// Without the header of a file
std::string MakeBitmap(uint32_t color)
{
    const BITMAPINFOHEADER header{
        .biSize = sizeof(header), .biWidth = 1, .biHeight = 1, .biPlanes = 1, .biBitCount = 24};
    return Bytes(header) + Bytes(color);
}

std::string EncodeBase64(const std::string& data)
{
    constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    for (size_t i = 0; i < data.size(); i += 3)
    {
        uint32_t bits = 0;
        for (size_t j = 0; j < 3; ++j)
        {
            bits = bits << 8 | (i + j < data.size() ? static_cast<uint8_t>(data[i + j]) : 0);
        }
        for (int shift = 18; shift >= 0; shift -= 6)
        {
            text += kLetters[bits >> shift & 63];
        }
    }
    return text;
}

// In the way of Zstandard, but nothing becomes smaller.
std::string PackZstandard(const std::string& data)
{
    const auto length = static_cast<uint32_t>(data.size());
    return "\x28\xb5\x2f\xfd\xa0"s + Bytes(length) + Bytes(length << 3 | 1).substr(0, 3) + data;
}

struct ArchivedFile
{
    std::string name;
    std::string content;
};

// Nothing is compressed. With large numbers, all of them are somewhere else.
std::string MakeArchive(const std::vector<ArchivedFile>& files, bool isLarge = false)
{
    std::string archive;
    std::string list;
    for (const auto& [name, content] : files)
    {
        const auto size = static_cast<uint32_t>(content.size());
        const auto place = static_cast<uint32_t>(archive.size());
        const std::string sizes = Bytes(isLarge ? UINT32_MAX : size) + Bytes(isLarge ? UINT32_MAX : size);
        const std::string more =
            isLarge ? "\1\0\x18\0"s + Bytes(uint64_t{size}) + Bytes(uint64_t{size}) + Bytes(uint64_t{place}) : "";
        const std::string lengths =
            Bytes(static_cast<uint16_t>(name.size())) + Bytes(static_cast<uint16_t>(more.size()));
        archive += "PK\3\4\x14\0\0\0\0\0\0\0\0\0\0\0\0\0"s + sizes + lengths + name + more + content;
        list += "PK\1\2\x14\0\x14\0\0\0\0\0\0\0\0\0\0\0\0\0"s + sizes + lengths + std::string(10, '\0') +
                Bytes(isLarge ? UINT32_MAX : place) + name + more;
    }
    const auto place = static_cast<uint32_t>(archive.size());
    const auto length = static_cast<uint32_t>(list.size());
    archive += list;
    if (isLarge)
    {
        const uint64_t end = archive.size();
        archive += "PK\6\6"s + std::string(36, '\0') + Bytes(uint64_t{length}) + Bytes(uint64_t{place});
        archive += "PK\6\7\0\0\0\0"s + Bytes(end) + "\1\0\0\0"s;
    }
    return archive + "PK\5\6"s + std::string(8, '\0') + Bytes(isLarge ? UINT32_MAX : length) +
           Bytes(isLarge ? UINT32_MAX : place) + "\0\0"s;
}

TEST(Preview, IsInTheArchivesOfManyPrograms)
{
    for (const char* name : {"preview.jpg", "QuickLook/Thumbnail.jpg", "previews/preview.png", "Metadata/plate_1.png",
                             "metadata/thumbnails/thumbnail.bmp", "thumbnails/Thumbnail.png", "docProps/thumbnail.jpeg",
                             "Something[Active]/Previews/small.png"})
    {
        for (const bool isLarge : {false, true})
        {
            EXPECT_EQ(ColorOf(MakeArchive({{"other.png", MakePng(kBlue)}, {name, MakePng(kRed)}}, isLarge)), kRed)
                << name;
        }
    }
    // The better one counts.
    EXPECT_EQ(ColorOf(MakeArchive({{"docProps/thumbnail.jpeg", MakePng(kBlue)}, {"preview.jpg", MakePng(kRed)}})),
              kRed);
    // Pictures inside of a document say nothing about it.
    EXPECT_EQ(ColorOf(MakeArchive({{"[Content_Types].xml", "text"},
                                   {"word/media/image1.png", MakePng(kRed)},
                                   {"word/media/image2.png", MakePng(kRed)}})),
              0u);
}

TEST(Preview, IsTheCoverOfABook)
{
    const auto makeBook = [](const std::string& description) {
        const std::string container =
            R"(<container><rootfiles><rootfile full-path="OEBPS/book.opf"/></rootfiles></container>)";
        return MakeArchive({{"mimetype", "application/epub+zip"},
                            {"META-INF/container.xml", container},
                            {"OEBPS/book.opf", description},
                            {"OEBPS/images/a b.png", MakePng(kRed)},
                            {"OEBPS/map.png", MakePng(kBlue)}});
    };
    const std::string map = R"(<item id="map" href="map.png" media-type="image/png"/>)";
    const std::string image = R"(<item media-type="image/png" id="i1" href="images/a%20b.png")";
    EXPECT_EQ(ColorOf(makeBook(R"(<meta content="i1" name="cover"/>)" + map + image + "/>")), kRed);
    EXPECT_EQ(ColorOf(makeBook(map + image + R"( properties="cover-image"/>)")), kRed);
    EXPECT_EQ(ColorOf(makeBook("<opf:meta name='cover' content='i1'/><opf:" + map.substr(1) +
                               "<opf:" + image.substr(1) + "/>")),
              kRed);
    EXPECT_EQ(ColorOf(makeBook(map + image + "/>")), 0u) << "nobody says which one it is";
}

TEST(Preview, IsTheFirstPageOfAComic)
{
    EXPECT_EQ(ColorOf(MakeArchive({{"page10.png", MakePng(kBlue)},
                                   {"page2.png", MakePng(kRed)},
                                   {"page11.png", MakePng(kBlue)},
                                   {"__MACOSX/._page1.png", "remarks of a Mac"},
                                   {"ComicInfo.xml", "text"}})),
              kRed);
}

TEST(Preview, IsInDrawings)
{
    const auto makeAutoCad = [](uint8_t kind, const std::string& picture) {
        const std::string mark = "\x1f\x25\x6d\x07\xd4\x36\x28\x28\x9d\x57\xca\x3f\x9d\x44\x10\x2b"s;
        const uint32_t list = 64;
        const uint32_t place = 128;
        std::string file = "AC1027" + std::string(7, '\0') + Bytes(list);
        file.resize(list);
        file += mark + Bytes(0u) + "\2"s; // one of them says something else
        file += "\1"s + Bytes(0u) + Bytes(80u);
        file += static_cast<char>(kind) + Bytes(place) + Bytes(static_cast<uint32_t>(picture.size()));
        file.resize(place);
        return file + picture;
    };
    EXPECT_EQ(ColorOf(makeAutoCad(6, MakePng(kRed))), kRed);
    EXPECT_EQ(ColorOf(makeAutoCad(2, MakeBitmap(kGreen))), kGreen);
    EXPECT_EQ(ColorOf(makeAutoCad(3, "a drawing of Windows")), 0u);

    const std::string bitmap = Bytes(8u) + MakeBitmap(kGreen);
    EXPECT_EQ(ColorOf("RIFF\0\0\0\0CDR9vrsn\2\0\0\0\0\0DISP"s + Bytes(static_cast<uint32_t>(bitmap.size())) + bitmap),
              kGreen);
}

TEST(Preview, IsInTheFilesOfAdobe)
{
    std::string picture = EncodeBase64(MakePng(kRed));
    picture.insert(40, "&#xA;"); // the end of a line
    const std::string description = "<?xpacket begin=?><xmpGImg:format>JPEG</xmpGImg:format><xmpGImg:image>" + picture +
                                    "</xmpGImg:image><xmpGImg:image>second page</xmpGImg:image>";
    EXPECT_EQ(ColorOf("%!PS-Adobe-3.0 EPSF-3.0\n" + description), kRed);
    EXPECT_EQ(ColorOf("%!PS-Adobe-3.0 EPSF-3.0\nshowpage and nothing else"), 0u);
    const std::string png = MakePng(kGreen);
    EXPECT_EQ(ColorOf("\xc5\xd0\xd3\xc6"s + std::string(16, '\0') + Bytes(32u) +
                      Bytes(static_cast<uint32_t>(png.size())) + "\xff\xff\0\0"s + png),
              kGreen);

    // Two pages describe the file, and the one with the higher number is newer.
    const auto makePage = [](uint64_t changes, uint32_t pages) {
        std::string page = "\x06\x06\xed\xf5\xd8\x1d\x46\xe5\xbd\x31\xef\xe7\xfe\x74\xb7\x1d"s;
        page.resize(264);
        page += Bytes(changes) + std::string(8, '\0') + Bytes(pages);
        page.resize(4096);
        return page;
    };
    const auto makePiece = [](const std::string& content) {
        return "\xde\x39\x39\x79\x51\x88\x4b\x6c\x8e\x63\xee\xf8\xae\xe0\xdd\x38"s + std::string(8, '\0') +
               Bytes(static_cast<uint32_t>(content.size())) + std::string(4, '\0') + content + std::string(32, '\1');
    };
    const std::string pieces = makePiece("something else") + makePiece(Bytes(0u) + description);
    EXPECT_EQ(ColorOf(makePage(1, 1) + makePage(2, 2) + pieces), kRed);
    EXPECT_EQ(ColorOf(makePage(4, 2) + makePage(3, 1) + pieces), kRed);
}

TEST(Preview, IsInModels)
{
    const std::string png = MakePng(kRed);

    // SolidWorks exchanges the two halves of the letters. The first piece only looks like one.
    std::string name = "PreviewPNG";
    std::ranges::transform(name, name.begin(), [](char letter) {
        const auto byte = static_cast<uint8_t>(letter);
        return static_cast<char>(byte >> 4 | byte << 4);
    });
    const auto makePiece = [&](const std::string& content, uint32_t size) {
        return "\x14\0\6\0\x08\0"s + Bytes(0u) + Bytes(0u) + Bytes(static_cast<uint32_t>(content.size())) +
               Bytes(size) + Bytes(static_cast<uint32_t>(name.size())) + name + content;
    };
    EXPECT_EQ(ColorOf("abcd\0\0\0\4"s + makePiece("nothing", 20) +
                      makePiece(Pack(png, -MAX_WBITS), static_cast<uint32_t>(png.size()))),
              kRed);

    // Older versions and other programs use a storage of Windows.
    for (const wchar_t* stream : {L"PreviewPNG", L"RevitPreview4.0", L"\5Zrxrt4arFafyu34gYa3l3ohgHg"})
    {
        wil::com_ptr<ILockBytes> bytes;
        THROW_IF_FAILED(CreateILockBytesOnHGlobal(nullptr, TRUE, &bytes));
        wil::com_ptr<IStorage> storage;
        THROW_IF_FAILED(StgCreateDocfileOnILockBytes(bytes.get(), STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE,
                                                     0, &storage));
        wil::com_ptr<IStream> content;
        THROW_IF_FAILED(storage->CreateStream(stream, STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &content));
        THROW_IF_FAILED(content->Write(("something" + png).data(), static_cast<ULONG>(9 + png.size()), nullptr));
        THROW_IF_FAILED(storage->Commit(STGC_DEFAULT));
        STATSTG status{};
        THROW_IF_FAILED(bytes->Stat(&status, STATFLAG_NONAME));
        std::string file(status.cbSize.LowPart, '\0');
        THROW_IF_FAILED(bytes->ReadAt({}, file.data(), status.cbSize.LowPart, nullptr));
        EXPECT_EQ(ColorOf(file), kRed) << wil::make_process_heap_string(stream).get();
    }

    const std::string bitmap = MakeBitmap(kGreen);
    const std::string pixels = Pack(bitmap.substr(40), MAX_WBITS);
    for (const bool isNew : {false, true})
    {
        const std::string length = std::string(isNew ? 8 : 4, '\7');
        const std::string rhino = "3D Geometry File Format "s + (isNew ? "      70" : "       4") + "\x25\x80\0\x20"s +
                                  length + bitmap.substr(0, 40) + Bytes(4u) + Bytes(0u) + "\1"s + "\0\x80\0\x40"s +
                                  length + pixels + "end";
        EXPECT_EQ(ColorOf(rhino), kGreen) << isNew;

        const std::string pixel = Bytes(1u) + Bytes(1u) + "\0\0\xff\xff"s; // red comes first
        const std::string address(8, '\5');
        const std::string blender = isNew ? "BLENDER17-01v0500REND\0\0\0\0"s + address + Bytes(uint64_t{4}) +
                                                Bytes(uint64_t{1}) + "abcdTEST\0\0\0\0"s + address +
                                                Bytes(uint64_t{12}) + Bytes(uint64_t{1}) + pixel
                                          : "BLENDER-v400REND"s + Bytes(4u) + address + Bytes(0u) + Bytes(1u) +
                                                "abcdTEST"s + Bytes(12u) + address + Bytes(0u) + Bytes(1u) + pixel;
        EXPECT_EQ(ColorOf(blender), kBlue) << isNew;
        EXPECT_EQ(ColorOf(PackZstandard(blender)), kBlue) << isNew;
        EXPECT_EQ(ColorOf(Pack(blender, 16 + MAX_WBITS)), kBlue) << isNew;
    }
}

TEST(Preview, IsInTheRemarksForAPrinter)
{
    const auto makeRemark = [](const char* size, uint32_t color) {
        std::string text = "; thumbnail begin "s + size + " 100\n";
        const std::string picture = EncodeBase64(MakePng(color));
        for (size_t i = 0; i < picture.size(); i += 20)
        {
            text += "; " + picture.substr(i, 20) + "\n";
        }
        return text + "; thumbnail end\n";
    };
    EXPECT_EQ(ColorOf("; made by a slicer\n" + makeRemark("16x16", kBlue) + makeRemark("300x200", kRed) +
                      makeRemark("48x48", kBlue) + "G28\n"),
              kRed);
    EXPECT_EQ(ColorOf("; made by a slicer\nG28 ; begin 4x4\n"), 0u);
}

TEST(Preview, IsInPaintings)
{
    const std::string red = MakePng(kRed);
    const std::string blue = MakePng(kBlue);
    EXPECT_EQ(ColorOf("\0\xffKA\x0b\0"s + blue + "something" + red + "end"), kRed) << "the last one";
    EXPECT_EQ(ColorOf("\xff\xfe\xff\x0eS\0k\0e\0t\0c\0h\0U\0p\0"s + red + blue), kRed) << "the first one";
    EXPECT_EQ(ColorOf("PDN3\1\0\0<pdnImage><custom><thumb png=\""s + EncodeBase64(red) + "\"/></custom></pdnImage>"),
              kRed);
    const auto makeBlock = [](const std::string& picture) {
        return "~BK\0\x12\0"s + Bytes(0u) + Bytes(14u) + Bytes(static_cast<uint32_t>(picture.size())) +
               std::string(6, '\0') + picture;
    };
    EXPECT_EQ(ColorOf("Paint Shop Pro Image File\n\x1a\0\0\0\0\0"s + makeBlock(blue) + makeBlock(red + "longer")),
              kRed);
}

// The picture is so large that it is on several pages of the database.
TEST(Preview, IsInDatabases)
{
    const std::vector<uint8_t> file = ReadFile(MediaPath("preview.clip"));
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream({file.begin(), file.end()}).get()));
    ASSERT_NE(reader, nullptr);
    EXPECT_EQ(reader->Width(), 160);
    EXPECT_EQ(reader->Height(), 120);
}

TEST(Preview, IsAThumbnail)
{
    const lc::Picture picture =
        lc::CreateThumbnail(ToStream(MakeArchive({{"preview.jpg", MakePng(kRed)}})).get(), L"letter.pages", 256);
    EXPECT_EQ(picture.width, 1);
    EXPECT_EQ(picture.pixels, (std::vector<uint8_t>{0, 0, 255, 255}));
    EXPECT_THROW(lc::CreateThumbnail(ToStream(MakeArchive({{"document.xml", "text"}})).get(), L"letter.docx", 256),
                 wil::ResultException);
}

TEST(Preview, BelongsToFilesThatAreNoPictures)
{
    std::set<std::wstring_view> extensions;
    for (const wchar_t* extension : lc::PreviewExtensions())
    {
        EXPECT_TRUE(extensions.insert(extension).second);
        for (const lc::ImagingClass& type : lc::ImagingClasses())
        {
            for (const lc::PictureFormat& format : type.formats)
            {
                EXPECT_FALSE(std::ranges::any_of(
                    format.extensions, [&](const wchar_t* each) { return each == std::wstring_view(extension); }));
            }
        }
    }
}

} // namespace
} // namespace lctest
