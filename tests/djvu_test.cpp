// Books and documents that somebody has scanned. The tests write small ones, in which every pixel tells whether it is
// at the right place.

#include "pch.h"

#include "image/previews.h"
#include "support/djvu_writer.h"
#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

const Rows kLetter = {
    "##...", //
    "#.#..", //
    "#..##", //
    "#####", //
};
const Rows kOther = {
    "##...", //
    "#.##.", //
    "#..##", //
    "####.", //
};

std::string MakeBook(const std::string& pieces)
{
    return "AT&T" + MakePiece("FORM", pieces);
}

std::string MakeScan(const std::string& pieces)
{
    return MakeBook("DJVU" + pieces);
}

// Whether a letter is there, with everything around it being white. Every pixel of the page is one point.
void ExpectLetter(const Page& page, const Rows& letter, int left, int top, uint32_t color = 0)
{
    for (int y = -1; y <= static_cast<int>(letter.size()); ++y)
    {
        for (int x = -1; x <= static_cast<int>(letter[0].size()); ++x)
        {
            const bool isInside =
                y >= 0 && y < static_cast<int>(letter.size()) && x >= 0 && x < static_cast<int>(letter[0].size());
            const bool isBlack = isInside && letter[static_cast<size_t>(y)][static_cast<size_t>(x)] == '#';
            EXPECT_EQ(page.At(static_cast<float>(left + x) + 0.5f, static_cast<float>(top + y) + 0.5f),
                      isBlack ? color : kWhite)
                << x << ", " << y << " of the letter at " << left << ", " << top;
        }
    }
}

TEST(ScannedBook, TextsAreUnpacked)
{
    std::string all;
    for (int i = 0; i < 3000; ++i)
    {
        all += static_cast<char>(i * i / 7);
    }
    for (const std::string& text : {"a"s, "banana, banana"s, "\0\0\xff\0"s, all})
    {
        const std::string packed = PackDjvuText(text);
        const std::vector<uint8_t> unpacked =
            lc::UnpackDjvuText({reinterpret_cast<const uint8_t*>(packed.data()), packed.size()});
        EXPECT_EQ(std::string(unpacked.begin(), unpacked.end()), text);
    }
}

TEST(ScannedBook, LettersHaveTheirPlace)
{
    InkWriter ink(60, 40);
    ink.Add(kLetter, 3, 2);
    ink.AddSame(0, kLetter, 12, 3, true);
    ink.Add(kOther, 30, 2);
    ink.AddSame(0, kLetter, 3, 20);
    ink.AddChanged(1, kOther, kLetter, 30, 20);
    ink.AddOther({"#", "#"}, 55, 33);
    const Page page(MakeScan(MakePageInfo(60, 40) + MakePiece("Sjbz", ink.Finish())), 60);
    EXPECT_EQ(page.Height(), 40);
    ExpectLetter(page, kLetter, 3, 2);
    ExpectLetter(page, kLetter, 12, 3);
    ExpectLetter(page, kOther, 30, 2);
    ExpectLetter(page, kLetter, 3, 20);
    ExpectLetter(page, kLetter, 30, 20);
    ExpectLetter(page, {"#", "#"}, 55, 33);
}

TEST(ScannedBook, PhotosAreBelowTheInk)
{
    // Of the photo, only every second pixel of the page is there.
    const std::string photo = MakeScannedPhoto(128, 32, {0xff0000, 0xff0000, 0x00ff00, 0x00ff00});
    InkWriter ink(256, 64);
    ink.Add(kLetter, 10, 10);
    ink.Add(kOther, 240, 10);
    const std::string colors =
        std::string("\x80\0\2", 3) + "\0\xff\xff"s + "\xff\0\0"s + "\0\0\2"s + PackDjvuText("\0\1\0\0"s);
    const Page page(MakeScan(MakePageInfo(256, 64) + MakePiece("BG44", photo) + MakePiece("Sjbz", ink.Finish()) +
                             MakePiece("FGbz", colors)),
                    256);
    EXPECT_EQ(page.At(5, 50), kRed);
    EXPECT_EQ(page.At(250, 50), kGreen);
    EXPECT_EQ(page.At(10.5f, 10.5f), kBlue);
    EXPECT_EQ(page.At(13.5f, 10.5f), kRed) << "There is nothing beside the first line of the letter.";
    EXPECT_EQ(page.At(240.5f, 10.5f), kYellow);
}

TEST(ScannedBook, ColorsCanBeAPhoto)
{
    InkWriter ink(128, 32);
    ink.Add(kLetter, 5, 5);
    ink.Add(kLetter, 118, 5);
    const Page page(MakeScan(MakePageInfo(128, 32) + MakePiece("Sjbz", ink.Finish()) +
                             MakePiece("FG44", MakeScannedPhoto(128, 32, {0xff0000, 0xff0000, 0x00ff00, 0x00ff00}))),
                    128);
    ExpectLetter(page, kLetter, 5, 5, kRed);
    ExpectLetter(page, kLetter, 118, 5, kGreen);
}

TEST(ScannedBook, PagesCanHaveLettersInCommon)
{
    InkWriter letters(0, 0);
    letters.Add(kLetter, 0, 0, false);
    letters.Add(kOther, 0, 0, false);
    InkWriter ink(40, 30, 2);
    ink.AddSame(1, kOther, 4, 5);
    ink.AddSame(0, kLetter, 20, 5);
    const std::string common = MakePiece("FORM", "DJVI" + MakePiece("Djbz", letters.Finish()));
    const std::string page = MakePiece("FORM", "DJVU" + MakePageInfo(40, 30) + MakePiece("INCL", "letters") +
                                                   MakePiece("Sjbz", ink.Finish()));
    const auto makeList = [&](uint32_t place) {
        const std::string packed = PackDjvuText("\0\0\0\0\0\0\0\1letters\0page\0"s);
        const auto number = [](uint32_t value) {
            return std::string{'\0', static_cast<char>(value >> 16), static_cast<char>(value >> 8),
                               static_cast<char>(value)};
        };
        const auto behind = place + static_cast<uint32_t>(common.size());
        return MakePiece("DIRM", "\x81\0\2"s + number(place) + number(behind) + packed);
    };
    const auto place = static_cast<uint32_t>(16 + makeList(0).size());
    const Page shown(MakeBook("DJVM" + makeList(place) + common + page), 40);
    ExpectLetter(shown, kOther, 4, 5);
    ExpectLetter(shown, kLetter, 20, 5);
    // Pages can also be in other files. Then the list says less, and nothing follows.
    const std::string file = MakeBook("DJVM" + MakePiece("DIRM", "\1\0\2"s + PackDjvuText("\0"s)));
    EXPECT_THROW(Page(file, 40), wil::ResultException);
}

TEST(ScannedBook, PagesCanBeTurned)
{
    const auto makeTurned = [](char turn) {
        InkWriter ink(60, 40);
        ink.Add({"####", "####"}, 0, 0);
        return MakeScan(MakePageInfo(60, 40, turn) + MakePiece("Sjbz", ink.Finish()));
    };
    const Page half(makeTurned(2), 60);
    EXPECT_EQ(half.Height(), 40);
    EXPECT_EQ(half.At(58, 39), 0u);
    EXPECT_EQ(half.At(1, 1), kWhite);
    const Page left(makeTurned(6), 40);
    EXPECT_EQ(left.Height(), 60);
    EXPECT_EQ(left.At(1, 58), 0u);
    EXPECT_EQ(left.At(38, 1), kWhite);
    const Page right(makeTurned(5), 40);
    EXPECT_EQ(right.At(39, 2), 0u);
    EXPECT_EQ(right.At(1, 58), kWhite);
}

TEST(ScannedBook, PagesMayBeDamaged)
{
    InkWriter ink(60, 40);
    ink.Add(kLetter, 3, 2);
    ink.AddChanged(0, kLetter, kOther, 30, 20);
    const std::string file = MakeScan(MakePageInfo(60, 40) + MakePiece("Sjbz", ink.Finish()) +
                                      MakePiece("BG44", MakeScannedPhoto(30, 20, {0x00ff00})));
    for (size_t i = 0; i < file.size(); ++i)
    {
        for (const char letter : {'\0', '\x7f', '\xff'})
        {
            std::string damaged = file;
            damaged[i] = letter;
            for (const std::string& each : {damaged, file.substr(0, i)})
            {
                try
                {
                    if (const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(each).get())))
                    {
                        reader->Decode(100);
                    }
                }
                catch (const wil::ResultException&) // It only has to end.
                {
                }
            }
        }
    }
}

} // namespace
} // namespace lctest
