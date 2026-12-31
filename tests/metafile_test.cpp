// Drawings that Windows has recorded. The tests let it record some, and change them as other programs would.

#include "pch.h"

#include "image/open_picture.h"
#include "image/thumbnail_provider.h"
#include "support/made_files.h"

#include <gtest/gtest.h>
#include <shlwapi.h>
#include <zlib.h>

#include <atomic>
#include <functional>
#include <thread>

// Its headers want two macros that we do not have.
namespace Gdiplus
{
using std::max;
using std::min;
} // namespace Gdiplus
#include <gdiplus.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;
using Draw = std::function<void(HDC canvas)>;

constexpr uint32_t kNothing = 0;
constexpr uint32_t kRed = 0xffff0000;
constexpr uint32_t kBlue = 0xff0000ff;

void Fill(HDC canvas, int left, int top, int right, int bottom, COLORREF color)
{
    const wil::unique_hbrush brush(CreateSolidBrush(color));
    const RECT rectangle = {left, top, right, bottom};
    FillRect(canvas, &rectangle, brush.get());
}

constexpr COLORREF kRedInk = RGB(255, 0, 0);
constexpr COLORREF kBlueInk = RGB(0, 0, 255);

// The left quarter is red and the right one is blue, if it is 200 wide and 100 high.
void DrawFlag(HDC canvas)
{
    Fill(canvas, 0, 0, 50, 100, kRedInk);
    Fill(canvas, 150, 0, 200, 100, kBlueInk);
}

// The frame is in hundredths of a millimetre, and one unit is a tenth of a millimetre.
std::string RecordNew(const RECT& frame, const Draw& draw)
{
    const HDC canvas = CreateEnhMetaFileW(nullptr, nullptr, &frame, nullptr);
    THROW_LAST_ERROR_IF_NULL(canvas);
    SetMapMode(canvas, MM_LOMETRIC);
    SetMapMode(canvas, MM_ANISOTROPIC);
    SIZE size{};
    GetViewportExtEx(canvas, &size);
    SetViewportExtEx(canvas, size.cx, -size.cy, nullptr); // downwards
    draw(canvas);
    const wil::unique_any<HENHMETAFILE, decltype(&DeleteEnhMetaFile), DeleteEnhMetaFile> drawing(
        CloseEnhMetaFile(canvas));
    std::string data(GetEnhMetaFileBits(drawing.get(), 0, nullptr), '\0');
    GetEnhMetaFileBits(drawing.get(), static_cast<UINT>(data.size()), reinterpret_cast<BYTE*>(data.data()));
    return data;
}

std::string RecordOld(const Draw& draw)
{
    const HDC canvas = CreateMetaFileW(nullptr);
    THROW_LAST_ERROR_IF_NULL(canvas);
    draw(canvas);
    const wil::unique_any<HMETAFILE, decltype(&DeleteMetaFile), DeleteMetaFile> drawing(CloseMetaFile(canvas));
    std::string data(GetMetaFileBitsEx(drawing.get(), 0, nullptr), '\0');
    GetMetaFileBitsEx(drawing.get(), static_cast<UINT>(data.size()), data.data());
    return data;
}

// What programs put in front of old ones: the frame, and how many units an inch has
std::string MakeHeader(std::initializer_list<int> frame, int units)
{
    std::string header = "\xd7\xcd\xc6\x9a\0\0"s;
    for (const int number : frame)
    {
        header += Bytes(static_cast<int16_t>(number));
    }
    header += Bytes(static_cast<int16_t>(units)) + "\0\0\0\0"s;
    uint16_t sum = 0;
    for (size_t i = 0; i < header.size(); i += 2)
    {
        sum ^= static_cast<uint16_t>(static_cast<uint8_t>(header[i]) | static_cast<uint8_t>(header[i + 1]) << 8);
    }
    return header + Bytes(sum);
}

lc::Picture Open(const std::string& file, int size = 0)
{
    auto input = lc::InputStream::Create(ToStream(file).get());
    const lc::PictureFormat* const format = lc::FindPictureFormat(*input);
    THROW_HR_IF(E_UNEXPECTED, !format || format->kind != lc::PictureKind::Metafile);
    const auto reader = lc::OpenPicture(*format, std::move(input));
    EXPECT_TRUE(reader->HasAlpha());
    lc::Picture picture = reader->Decode(size);
    if (size == 0)
    {
        EXPECT_EQ(picture.width, reader->Width());
        EXPECT_EQ(picture.height, reader->Height());
    }
    return picture;
}

// The place is given in shares of the size.
uint32_t ColorAt(const lc::Picture& picture, double x, double y)
{
    const auto column = static_cast<size_t>(x * picture.width);
    const auto row = static_cast<size_t>(y * picture.height);
    uint32_t color = 0;
    memcpy(&color, &picture.pixels[4 * (row * picture.width + column)], sizeof(color));
    return color;
}

void ExpectFlag(const lc::Picture& picture, const char* what)
{
    EXPECT_NEAR(static_cast<double>(picture.width) / picture.height, 2, 0.03) << what;
    EXPECT_EQ(ColorAt(picture, 0.02, 0.1), kRed) << what;
    EXPECT_EQ(ColorAt(picture, 0.2, 0.9), kRed) << what;
    EXPECT_EQ(ColorAt(picture, 0.3, 0.5), kNothing) << what;
    EXPECT_EQ(ColorAt(picture, 0.7, 0.5), kNothing) << what;
    EXPECT_EQ(ColorAt(picture, 0.8, 0.1), kBlue) << what;
    EXPECT_EQ(ColorAt(picture, 0.98, 0.9), kBlue) << what;
}

TEST(Metafile, NewOnesAreSeen)
{
    const std::string file = RecordNew({0, 0, 2000, 1000}, DrawFlag);
    const lc::Picture picture = Open(file);
    EXPECT_EQ(picture.width, 1024) << "They consist of shapes, so they can be as large as we want.";
    ExpectFlag(picture, "whole");
    const lc::Picture thumbnail = Open(file, 96);
    EXPECT_EQ(thumbnail.width, 96);
    ExpectFlag(thumbnail, "thumbnail");
    // Large ones keep their size.
    EXPECT_NEAR(Open(RecordNew({0, 0, 40'000, 20'000}, DrawFlag)).width, 1512, 20);
}

TEST(Metafile, OldOnesHaveAFrame)
{
    ExpectFlag(Open(MakeHeader({0, 0, 200, 100}, 100) + RecordOld(DrawFlag)), "The header says how large it is.");
    const auto withWindow = [](HDC canvas) {
        SetMapMode(canvas, MM_ANISOTROPIC);
        SetWindowOrgEx(canvas, 0, 0, nullptr);
        SetWindowExtEx(canvas, 200, 100, nullptr);
        DrawFlag(canvas);
    };
    ExpectFlag(Open(RecordOld(withWindow)), "It has no header, but a window.");
    ExpectFlag(Open(MakeHeader({0, 0, 4000, 2000}, 1440) + RecordOld(withWindow)),
               "The window counts for what is inside.");
    ExpectFlag(Open(MakeHeader({0, 0, 200, 100}, 100) + RecordOld([](HDC canvas) {
                        SetMapMode(canvas, MM_ANISOTROPIC);
                        SetViewportOrgEx(canvas, 500, 500, nullptr);
                        SetViewportExtEx(canvas, 30, 3000, nullptr);
                        SetWindowExtEx(canvas, 200, 100, nullptr);
                        DrawFlag(canvas);
                    })),
               "What is said about the device was for another one.");
    ExpectFlag(Open(MakeHeader({-100, -50, 100, 50}, 100) + RecordOld([](HDC canvas) {
                        Fill(canvas, -100, -50, -50, 50, kRedInk);
                        Fill(canvas, 50, -50, 100, 50, kBlueInk);
                    })),
               "It begins at the left of nothing.");
}

TEST(Metafile, TheyCanBePacked)
{
    constexpr int kGzip = 16 + MAX_WBITS;
    ExpectFlag(Open(Pack(RecordNew({0, 0, 2000, 1000}, DrawFlag), kGzip)), ".emz");
    ExpectFlag(Open(Pack(MakeHeader({0, 0, 200, 100}, 100) + RecordOld(DrawFlag), kGzip)), ".wmz");
    // Many other things are packed as well.
    const auto input = lc::InputStream::Create(ToStream(Pack("Something else", kGzip)).get());
    EXPECT_EQ(lc::FindPictureFormat(*input), nullptr);
}

// The same flag in the language of GDI+, and nothing for older programs
static std::string RecordForNewer()
{
    ULONG_PTR token = 0;
    const Gdiplus::GdiplusStartupInput setup;
    THROW_HR_IF(E_FAIL, Gdiplus::GdiplusStartup(&token, &setup, nullptr) != Gdiplus::Ok);
    const auto end = wil::scope_exit([&] { Gdiplus::GdiplusShutdown(token); });
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(nullptr, 0));
    THROW_IF_NULL_ALLOC(stream);
    const wil::unique_hdc screen(CreateCompatibleDC(nullptr));
    {
        Gdiplus::Metafile recorded(stream.get(), screen.get(), Gdiplus::RectF(0, 0, 200, 100),
                                   Gdiplus::MetafileFrameUnitMillimeter, Gdiplus::EmfTypeEmfPlusOnly);
        Gdiplus::Graphics canvas(&recorded);
        canvas.SetPageUnit(Gdiplus::UnitMillimeter);
        const Gdiplus::SolidBrush red(Gdiplus::Color(255, 0, 0));
        const Gdiplus::SolidBrush blue(Gdiplus::Color(0, 0, 255));
        canvas.FillRectangle(&red, 0, 0, 50, 100);
        canvas.FillRectangle(&blue, 150, 0, 50, 100);
    }
    STATSTG about{};
    THROW_IF_FAILED(stream->Stat(&about, STATFLAG_NONAME));
    std::string file(static_cast<size_t>(about.cbSize.QuadPart), '\0');
    THROW_IF_FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr));
    THROW_IF_FAILED(stream->Read(file.data(), static_cast<ULONG>(file.size()), nullptr));
    return file;
}

TEST(Metafile, SomeAreOnlyForNewerPrograms)
{
    const lc::Picture picture = Open(RecordForNewer());
    EXPECT_EQ(ColorAt(picture, 0.1, 0.5), kRed);
    EXPECT_EQ(ColorAt(picture, 0.5, 0.5), kNothing);
    EXPECT_EQ(ColorAt(picture, 0.9, 0.5), kBlue);
}

// Explorer asks for several thumbnails at the same time, and GDI+ ends when nobody needs it any more.
TEST(Metafile, SeveralAreDrawnAtTheSameTime)
{
    const std::string file = RecordForNewer();
    const lc::Picture expected = lc::CreateThumbnail(ToStream(file).get(), L"drawing.emf", 96);
    EXPECT_EQ(ColorAt(expected, 0.1, 0.5), kRed);
    constexpr int kThreads = 6;
    constexpr int kEach = 8;
    std::atomic<int> same = 0;
    {
        std::vector<std::jthread> threads;
        for (int i = 0; i < kThreads; ++i)
        {
            threads.emplace_back([&] {
                for (int k = 0; k < kEach; ++k)
                {
                    same += lc::CreateThumbnail(ToStream(file).get(), L"drawing.emf", 96).pixels == expected.pixels;
                }
            });
        }
    }
    EXPECT_EQ(same, kThreads * kEach);
}

// Most are black, and nobody would see them if Windows is dark.
TEST(Metafile, ThumbnailsHaveABackground)
{
    const std::string file = RecordNew({0, 0, 2000, 1000}, [](HDC canvas) { Fill(canvas, 0, 0, 50, 100, 0); });
    const lc::Picture thumbnail = lc::CreateThumbnail(ToStream(file).get(), L"drawing.emf", 96);
    EXPECT_EQ(ColorAt(thumbnail, 0.1, 0.5), 0xff000000);
    EXPECT_EQ(ColorAt(thumbnail, 0.9, 0.5), 0xffffffff);
}

TEST(Metafile, TheyMayBeDamaged)
{
    const std::string file = RecordNew({0, 0, 2000, 1000}, DrawFlag);
    const std::string old = MakeHeader({0, 0, 200, 100}, 100) + RecordOld(DrawFlag);
    for (const std::string& whole : {file, old})
    {
        for (size_t place = 0; place < whole.size(); ++place)
        {
            std::string damaged = whole;
            damaged[place] = static_cast<char>(damaged[place] ^ 0x81);
            try
            {
                Open(damaged, 16);
                Open(whole.substr(0, place), 16);
            }
            catch (const wil::ResultException&) // It must only not do anything worse.
            {
            }
        }
    }
}

} // namespace
} // namespace lctest
