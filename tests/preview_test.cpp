// Files of other programs with a small picture inside, which are made here. All of these pictures have one colour.

#include "pch.h"

#include "image/picture_formats.h"
#include "image/previews.h"
#include "image/thumbnail_provider.h"
#include "support/made_files.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <zlib.h>

#include <format>
#include <set>
#include <sstream>

namespace lctest
{
namespace
{

using namespace std::string_literals;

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

// Without the header of a file
std::string MakeBitmap(uint32_t color)
{
    const BITMAPINFOHEADER header{
        .biSize = sizeof(header), .biWidth = 1, .biHeight = 1, .biPlanes = 1, .biBitCount = 24};
    return Bytes(header) + Bytes(color);
}

// In the way of Zstandard, but nothing becomes smaller.
std::string PackZstandard(const std::string& data)
{
    const auto length = static_cast<uint32_t>(data.size());
    return "\x28\xb5\x2f\xfd\xa0"s + Bytes(length) + Bytes(length << 3 | 1).substr(0, 3) + data;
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

// The same pages in archives of other programs. That of 7-Zip is a file, because it is compressed.
TEST(Preview, IsTheFirstPageOfAComicInAnyArchive)
{
    const std::vector<ArchivedFile> files = {
        {"page 10.png", MakePng(kBlue)},
        {"ComicInfo.xml", "text"},
        {"page 2.png", MakePng(kRed)},
        {"page 3.png", MakePng(kBlue)},
    };
    EXPECT_EQ(ColorOf(MakeTar(files)), kRed);

    const auto checksum = [](const std::string& data) {
        return static_cast<uint32_t>(
            crc32(0, reinterpret_cast<const Bytef*>(data.data()), static_cast<uInt>(data.size())));
    };
    const auto makeBlock = [&](const std::string& block) {
        return Bytes(static_cast<uint16_t>(checksum(block))) + block;
    };
    std::string rar = "Rar!\x1a\x07\0"s + makeBlock("\x73\0\0\x0d\0"s + std::string(6, '\0'));
    for (const auto& [name, content] : files)
    {
        const auto size = static_cast<uint32_t>(content.size());
        rar += makeBlock("\x74\0\x80"s + Bytes(static_cast<uint16_t>(32 + name.size())) + Bytes(size) + Bytes(size) +
                         "\2"s + Bytes(checksum(content)) + Bytes(0x58210000u) + "\x14\x30"s +
                         Bytes(static_cast<uint16_t>(name.size())) + Bytes(0x20u) + name) +
               content;
    }
    rar += "\xc4\x3d\x7b\0\x40\x07\0"s;
    EXPECT_EQ(ColorOf(rar), kRed);
    EXPECT_EQ(ColorOf(rar.substr(0, rar.size() / 2)), kBlue) << "This is all that has been copied.";

    const std::vector<uint8_t> packed = ReadFile(MediaPath("comic.cb7"));
    EXPECT_EQ(ColorOf({packed.begin(), packed.end()}), kRed);
}

TEST(Preview, IsInBooksForKindles)
{
    const auto makeBook = [](const std::string& more, const std::vector<std::string>& pictures) {
        std::string description(16 + 232, '\0');
        description.replace(16, 8, "MOBI" + Bytes(_byteswap_ulong(232)));
        description.replace(108, 4, Bytes(_byteswap_ulong(2)));
        std::vector<std::string> pieces = {description + more, "the text"};
        pieces.insert(pieces.end(), pictures.begin(), pictures.end());
        std::string file = "a book";
        file.resize(60);
        file += "BOOKMOBI";
        file.resize(76);
        file += Bytes(_byteswap_ushort(static_cast<uint16_t>(pieces.size())));
        auto place = static_cast<uint32_t>(file.size() + 8 * pieces.size());
        for (const std::string& piece : pieces)
        {
            file += Bytes(_byteswap_ulong(place)) + Bytes(0u);
            place += static_cast<uint32_t>(piece.size());
        }
        for (const std::string& piece : pieces)
        {
            file += piece;
        }
        return file;
    };
    const auto makeEntry = [](uint32_t kind, const std::string& content) {
        const auto length = static_cast<uint32_t>(8 + content.size());
        return Bytes(_byteswap_ulong(kind)) + Bytes(_byteswap_ulong(length)) + content;
    };
    const std::string cover = "EXTH" + Bytes(_byteswap_ulong(60)) + Bytes(_byteswap_ulong(2)) +
                              makeEntry(100, "somebody") + makeEntry(201, Bytes(_byteswap_ulong(1)));
    EXPECT_EQ(ColorOf(makeBook(cover, {MakePng(kBlue), MakePng(kRed)})), kRed);
    EXPECT_EQ(ColorOf(makeBook("", {MakePng(kBlue), MakePng(kRed)})), kBlue) << "Old books begin with it.";
    EXPECT_EQ(ColorOf(makeBook(cover, {})), 0u);
}

TEST(Preview, IsInFictionBooks)
{
    const auto makeBook = [](const std::string& cover) {
        return R"(<?xml version="1.0" encoding="utf-8"?><FictionBook xmlns:l="http://www.w3.org/1999/xlink">)"
               R"(<description><title-info>)" +
               cover + R"(</title-info></description><body><image l:href="#map.png"/></body>)" +
               R"(<binary id="map.png" content-type="image/png">)" + EncodeBase64(MakePng(kBlue)) +
               R"(</binary><binary id="cover.png" content-type="image/png">)" + EncodeBase64(MakePng(kRed)) +
               "</binary></FictionBook>";
    };
    const std::string cover = R"(<coverpage><image l:href="#cover.png"/></coverpage>)";
    EXPECT_EQ(ColorOf(makeBook(cover)), kRed);
    EXPECT_EQ(ColorOf("\xef\xbb\xbf" + makeBook(cover)), kRed);
    EXPECT_EQ(ColorOf(makeBook("")), kBlue) << "The first picture has to do.";
    EXPECT_EQ(lc::CreateThumbnail(ToStream(makeBook(cover)).get(), L"book.fb2", 256).width, 1)
        << "Drawings begin in the same way.";
    EXPECT_EQ(ColorOf(R"(<?xml version="1.0"?><other/>)"), 0u);
}

// A drawing consists of numbers and values in turns.
std::string MakeDxf(const std::string& things, const std::string& blocks = "")
{
    // One layer is switched off. A blue frame goes from 0 to 100.
    std::string text = "0 SECTION 2 TABLES 0 LAYER 2 seen 70 0 62 3 0 LAYER 2 hidden 70 0 62 -1 0 ENDSEC "
                       "0 SECTION 2 BLOCKS " +
                       blocks +
                       "0 ENDSEC 0 SECTION 2 ENTITIES 0 LWPOLYLINE 8 0 62 5 90 4 70 1 "
                       "10 0 20 0 10 100 20 0 10 100 20 100 10 0 20 100 " +
                       things + " 0 ENDSEC 0 EOF";
    std::ranges::replace(text, ' ', '\n');
    return text;
}

TEST(Preview, DrawsLines)
{
    struct Case
    {
        const char* name;
        std::string things;
        std::vector<std::pair<int, int>> places;
        std::vector<std::pair<int, int>> empty;
        std::string blocks;
    };
    const std::string block = "0 BLOCK 2 part 10 5 20 0 0 LINE 8 0 62 0 10 5 20 0 11 15 21 0 0 ENDBLK ";
    const Case cases[] = {
        {"line", "0 LINE 62 1 10 10 20 50 11 90 21 50", {{50, 50}, {20, 50}}, {{50, 55}, {95, 50}}, ""},
        {"circle", "0 CIRCLE 62 1 10 50 20 50 40 30", {{80, 50}, {50, 80}, {20, 50}}, {{50, 50}}, ""},
        {"arc", "0 ARC 62 1 10 50 20 50 40 30 50 270 51 90", {{80, 50}, {71, 71}, {71, 29}}, {{20, 50}}, ""},
        {"arc from behind", "0 ARC 62 1 10 -50 20 50 40 30 50 270 51 90 230 -1", {{20, 50}}, {{80, 50}}, ""},
        {"bend", "0 LWPOLYLINE 62 1 90 2 70 0 10 20 20 50 42 1 10 80 20 50", {{50, 20}}, {{50, 80}, {50, 50}}, ""},
        {"old line",
         "0 POLYLINE 62 1 66 1 70 1 0 VERTEX 10 20 20 20 0 VERTEX 10 80 20 20 42 -1 0 VERTEX 10 80 20 60 0 SEQEND",
         {{50, 20}, {50, 40}, {60, 40}},
         {{98, 40}, {50, 60}},
         ""},
        {"ellipse",
         "0 ELLIPSE 62 1 10 50 20 50 11 0 21 40 40 0.5 41 0 42 6.283185",
         {{50, 90}, {70, 50}},
         {{85, 50}},
         ""},
        {"spline",
         "0 SPLINE 62 1 71 3 40 0 40 0 40 0 40 0 40 1 40 1 40 1 40 1 "
         "10 20 20 20 10 20 20 80 10 80 20 80 10 80 20 20",
         {{50, 65}, {20, 21}},
         {{50, 80}},
         ""},
        {"block", "0 INSERT 2 part 62 1 10 50 20 50 41 3 42 3 50 90", {{50, 55}, {50, 78}}, {{65, 50}}, block},
        {"blocks",
         "0 INSERT 2 part 62 1 10 10 20 20 70 2 71 2 44 50 45 40",
         {{15, 20}, {65, 20}, {15, 60}, {65, 60}},
         {{40, 20}},
         block},
        {"area",
         "0 HATCH 62 1 70 1 91 2 92 2 72 0 73 1 93 4 10 20 20 20 10 80 20 20 10 80 20 80 10 20 20 80 "
         "92 0 93 1 72 2 10 50 20 50 40 15 50 0 51 360 73 1 97 0",
         {{25, 25}, {50, 30}, {70, 70}},
         {{50, 50}, {90, 50}},
         ""},
        {"four corners",
         "0 SOLID 62 1 10 20 20 20 11 80 21 20 12 20 22 60 13 80 23 60",
         {{50, 40}, {75, 55}},
         {{50, 70}},
         ""},
        {"letters", "0 TEXT 62 1 10 20 20 45 40 10 1 letters", {{50, 50}, {25, 50}}, {{50, 70}}, ""},
        {"hidden", "0 LINE 8 hidden 62 1 10 10 20 50 11 90 21 50", {}, {{50, 50}}, ""},
    };
    const auto draw = [](const std::string& file) {
        const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()));
        THROW_HR_IF_NULL(E_FAIL, reader);
        return reader->Decode(256);
    };
    for (const Case& each : cases)
    {
        std::string file = MakeDxf(each.things, each.blocks);
        const lc::Picture picture = draw(file);
        ASSERT_EQ(picture.width, 256) << each.name;
        ASSERT_EQ(picture.height, 256) << each.name;
        // Of the reddest pixel around this place
        const auto rednessAt = [&](const std::pair<int, int>& place) {
            const double scale = 0.92 * 256 / 100;
            int most = 0;
            for (int i = 0; i < 9; ++i)
            {
                const int x = static_cast<int>(128 + (place.first - 50) * scale) + i % 3 - 1;
                const int y = static_cast<int>(128 - (place.second - 50) * scale) + i / 3 - 1;
                const uint8_t* const pixel = &picture.pixels[4 * (static_cast<size_t>(y) * picture.width + x)];
                most = std::max(most, pixel[2] - pixel[1]);
            }
            return most;
        };
        for (const auto& place : each.places)
        {
            EXPECT_GT(rednessAt(place), 100) << each.name << " " << place.first << " " << place.second;
        }
        for (const auto& place : each.empty)
        {
            EXPECT_LT(rednessAt(place), 20) << each.name << " " << place.first << " " << place.second;
        }
        for (size_t length = 0; length < file.size(); length += 7)
        {
            ColorOf(file.substr(0, length)); // Whatever is missing, it must not fail.
        }
        std::ranges::replace(file, '\n', '\r'); // as on an old Mac
        EXPECT_EQ(draw(file).pixels, picture.pixels) << each.name;
    }
    // Nobody would see white on white.
    const lc::Picture white = draw(MakeDxf("0 LINE 62 7 10 0 20 50 11 100 21 50"));
    EXPECT_LT(white.pixels[4 * (size_t{128} * 256 + 128)], 150);
}

// The same drawing as numbers instead of a text
TEST(Preview, DrawsLinesOfComputers)
{
    const std::string text =
        MakeDxf("0 CIRCLE 62 1 10 50 20 50.25 40 30 0 LINE 62 1 10 10 20 50 11 90 21 -50 "
                "0 LWPOLYLINE 62 1 90 2 70 0 10 20 20 50 42 1 10 80 20 50 310 00FF 290 1 420 16711680");
    const auto convert = [&](bool isOld) {
        std::string file = "AutoCAD Binary DXF\r\n\x1a\0"s;
        std::istringstream groups(text);
        for (std::string code, value; std::getline(groups, code) && std::getline(groups, value);)
        {
            const int number = std::stoi(code);
            file += isOld ? std::string(1, static_cast<char>(number > 254 ? 255 : number)) : std::string();
            file += !isOld || number > 254 ? Bytes(static_cast<int16_t>(number)) : std::string();
            file += number < 10     ? value + "\0"s
                    : number < 60   ? Bytes(std::stod(value))
                    : number < 80   ? Bytes(static_cast<int16_t>(std::stoi(value)))
                    : number == 290 ? std::string(1, '\1')
                    : number == 310 ? "\2\0\xff"s
                                    : Bytes(static_cast<int32_t>(std::stoi(value)));
        }
        return file;
    };
    const auto draw = [](const std::string& file) {
        return lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()))->Decode(256).pixels;
    };
    const std::vector<uint8_t> expected = draw(text);
    for (const bool isOld : {false, true})
    {
        const std::string file = convert(isOld);
        EXPECT_EQ(draw(file), expected) << isOld;
        for (size_t length = 0; length < file.size(); length += 7)
        {
            EXPECT_NO_FATAL_FAILURE(ColorOf(file.substr(0, length)));
        }
    }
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

    // SolidWorks once had its own way: 16 pixels that are written as one, and then the end.
    const BITMAPINFOHEADER header{.biSize = sizeof(header),
                                  .biWidth = 16,
                                  .biHeight = 1,
                                  .biPlanes = 1,
                                  .biBitCount = 8,
                                  .biCompression = BI_RLE8,
                                  .biSizeImage = 4,
                                  .biClrUsed = 2};
    EXPECT_EQ(
        ColorOf(MakeStorage({{"Preview", Bytes(52u) + Bytes(header) + Bytes(kGreen) + Bytes(kRed) + "\x10\1\0\1"s},
                             {"Definition", "something"}})),
        kRed);

    const std::string bitmap = MakeBitmap(kGreen);
    const std::string pixels = Pack(bitmap.substr(40), MAX_WBITS);
    for (const bool isNew : {false, true})
    {
        const std::string length = std::string(isNew ? 8 : 4, '\7');
        const std::string rhino = "3D Geometry File Format "s + (isNew ? "      70" : "       4") + "\x25\x80\0\x20"s +
                                  length + bitmap.substr(0, 40) + Bytes(4u) + Bytes(0u);
        EXPECT_EQ(ColorOf(rhino + "\1\0\x80\0\x40"s + length + pixels + "end"), kGreen) << isNew;
        EXPECT_EQ(ColorOf(rhino + "\0"s + bitmap.substr(40) + "end"), kGreen) << isNew << " as it is";
        EXPECT_EQ(ColorOf(rhino + "\0"s + bitmap.substr(40, 3)), 0u) << isNew << " without its end";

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

// Whether a JPEG file has this colour, which changes a bit in it
bool IsNearly(uint32_t color, uint32_t expected)
{
    for (const int shift : {0, 8, 16})
    {
        if (std::abs(static_cast<int>(color >> shift & 255) - static_cast<int>(expected >> shift & 255)) > 8)
        {
            return false;
        }
    }
    return true;
}

TEST(Preview, IsInPartsOfMachines)
{
    const std::string red = MakeJpeg(kRed, 16, 12);
    const std::string blue = MakeJpeg(kBlue, 16, 12);
    const std::string name = MakeJpeg(kBlue, 90, 12); // of the maker, which is on every drawing
    const std::string junk = "numbers\xff\xd8\xff\xe0\0\x10JFIF and more of them"s;
    EXPECT_TRUE(IsNearly(ColorOf("V5_CFV2\0\0"s + junk + blue + junk + red + junk), kRed)) << "the last one of CATIA";
    EXPECT_TRUE(IsNearly(ColorOf("SPLMSSTR\6"s + junk + name + junk + red + junk + blue), kRed)) << "the first of NX";
    EXPECT_TRUE(IsNearly(ColorOf("#UGC:2 PART 1607 \n"s + junk + red), kRed));
    EXPECT_TRUE(
        IsNearly(ColorOf(MakeStorage({{"UG_PART", junk}, {"images/other", blue}, {"images/preview", red}})), kRed));
    EXPECT_EQ(ColorOf("#UGC:2 PART 1607 \n"s + junk + red.substr(0, red.size() - 2)), 0u) << "It does not end.";
    EXPECT_EQ(ColorOf("SPLMSSTR\6"s + junk), 0u);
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
