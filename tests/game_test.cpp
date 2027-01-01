// Files that people who make games give to each other. The tests write them, and all pictures in them have one colour.

#include "pch.h"

#include "image/previews.h"
#include "support/made_files.h"

#include <gtest/gtest.h>
#include <zlib.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

constexpr uint32_t kRed = 0xff0000;
constexpr uint32_t kGreen = 0x00ff00;
constexpr uint32_t kBlue = 0x0000ff;
constexpr uint32_t kYellow = 0xffff00;

lc::Picture Show(const std::string& file)
{
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()));
    THROW_HR_IF_NULL(E_FAIL, reader);
    return reader->Decode();
}

// Every channel rounded, because JPEG files change them a bit
uint32_t ColorAt(const lc::Picture& picture, int x, int y)
{
    const uint8_t* const pixel = &picture.pixels[size_t{4} * (size_t{1} * y * picture.width + x)];
    return (pixel[2] > 127 ? kRed : 0) | (pixel[1] > 127 ? kGreen : 0) | (pixel[0] > 127 ? kBlue : 0);
}

// --- Unreal ---------------------------------------------------------------------------------------------------------

std::string MakeAsset(const std::string& picture, int height, const std::string& version)
{
    const auto length = static_cast<uint32_t>(picture.size());
    return "\xc1\x83\x2a\x9e"s + version + "\x89PNG\r\n\x1a\n and names" + Bytes(1) + Bytes(height) + Bytes(length) +
           picture + "everything else";
}

TEST(GameFile, ThingsOfUnrealHaveAPicture)
{
    const auto colorOf = [](const std::string& file) { return ColorAt(Show(file), 0, 0); };
    // The program exchanges red and blue in the PNG files that it stores.
    EXPECT_EQ(colorOf(MakeAsset(MakePng(kBlue), 1, "++UE4+Release-4.27")), kRed);
    // In JPEG files, which have a negative height, it has only done so since version 5.8.
    EXPECT_EQ(colorOf(MakeAsset(MakeJpeg(kRed, 8, 8), -8, "++UE5+Release-5.3")), kRed);
    EXPECT_EQ(colorOf(MakeAsset(MakeJpeg(kBlue, 8, 8), -8, "++UE5+Release-5.9")), kRed);
    EXPECT_THROW(Show("\xc1\x83\x2a\x9e only a program"s), wil::ResultException);
    EXPECT_THROW(Show("\xc1\x83\x2a\x9e"s + MakePng(kBlue)), wil::ResultException) << "Nothing says what it is.";
}

// --- Unity ----------------------------------------------------------------------------------------------------------

// Every thing has a folder, which is called like its number. Nothing has to be packed well.
std::string MakePackage(const std::vector<std::pair<std::string, uint32_t>>& things,
                        const std::vector<ArchivedFile>& others = {}, const std::string& before = "")
{
    std::vector<ArchivedFile> files = others;
    size_t number = 0;
    for (const auto& [name, color] : things)
    {
        const std::string folder = before + std::string(31, 'a') + static_cast<char>('0' + number++) + "/";
        files.push_back({folder + "asset", std::string(1000 * number, 'x')});
        files.push_back({folder + "pathname", "Assets/" + name + "\n00"});
        files.push_back({folder + "preview.png", color == 0 ? MakePng(0u) : MakePng({color, color, color, 0})});
    }
    return Pack(MakeTar(files), 16 + MAX_WBITS);
}

TEST(GameFile, PackagesOfUnityShowWhatIsInside)
{
    // Finished things come first, and then what they are made of. Something without a picture is left out.
    const lc::Picture four = Show(MakePackage({
        {"wall.png", kYellow},
        {"sound.wav", 0},
        {"wood.mat", kGreen},
        {"tree.FBX", kBlue},
        {"house.prefab", kRed},
    }));
    ASSERT_EQ(four.width, 512);
    ASSERT_EQ(four.height, 512);
    EXPECT_EQ(ColorAt(four, 40, 124), kRed);
    EXPECT_EQ(ColorAt(four, 300, 124), kBlue);
    EXPECT_EQ(ColorAt(four, 40, 386), kGreen);
    EXPECT_EQ(ColorAt(four, 300, 386), kYellow);
    EXPECT_EQ(four.pixels[4 * (124 * 512 + 256) + 3], 0) << "between them";

    const lc::Picture one = Show(MakePackage({{"wood.mat", kBlue}, {"tree.obj", kRed}}, {}, "./"));
    EXPECT_EQ(one.width, 4);
    EXPECT_EQ(ColorAt(one, 0, 0), kRed) << "With fewer of them, the best one has to do.";
}

TEST(GameFile, PackagesOfTheShopHaveAPicture)
{
    const std::vector<std::pair<std::string, uint32_t>> things = {{"house.prefab", kBlue}};
    EXPECT_EQ(ColorAt(Show(MakePackage(things, {{".icon.png", MakePng(kRed)}})), 0, 0), kRed);
    EXPECT_EQ(ColorAt(Show(MakePackage(things, {{"./", ""}}, "./")), 0, 0), kBlue) << "A Mac begins like this.";
}

TEST(GameFile, FilesMayBeDamaged)
{
    EXPECT_THROW(Show(MakePackage({{"sound.wav", 0}})), wil::ResultException);
    const std::string file = MakePackage({{"house.prefab", kRed}, {"wood.mat", kBlue}});
    for (size_t i = 10; i < file.size(); i += 3)
    {
        std::string damaged = file;
        damaged[i] = static_cast<char>(~damaged[i]);
        for (const std::string& each : {damaged, file.substr(0, i)})
        {
            try
            {
                Show(each);
            }
            catch (const wil::ResultException&) // It only has to end.
            {
            }
        }
    }
}

} // namespace
} // namespace lctest
