// What is made of the numbers of a sensor. The scenes are imagined here, and so are the cameras that take photos of
// them.

#include "pch.h"

#include "image/camera_look.h"
#include "image/negative.h"
#include "image/noise.h"
#include "image/raw_photo_reader.h"
#include "image/sensor_photo.h"
#include "support/made_files.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <cmath>
#include <numbers>
#include <random>

namespace lctest
{
namespace
{

using Color = std::array<float, 3>;

Color ColorAt(const lc::LightPicture& picture, double x, double y)
{
    const auto valueAt = [&](int column, int row, size_t channel) {
        const int inside =
            std::clamp(row, 0, picture.height - 1) * picture.width + std::clamp(column, 0, picture.width - 1);
        return picture.values[size_t{3} * inside + channel];
    };
    const int left = static_cast<int>(std::floor(x));
    const int top = static_cast<int>(std::floor(y));
    const auto across = static_cast<float>(x - left);
    const auto down = static_cast<float>(y - top);
    Color color{};
    for (size_t channel = 0; channel < 3; ++channel)
    {
        const float above = std::lerp(valueAt(left, top, channel), valueAt(left + 1, top, channel), across);
        const float below = std::lerp(valueAt(left, top + 1, channel), valueAt(left + 1, top + 1, channel), across);
        color[channel] = std::lerp(above, below, down);
    }
    return color;
}

template <typename Function>
lc::LightPicture Draw(int width, int height, Function colorAt)
{
    lc::LightPicture picture{.width = width, .height = height};
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const Color color = colorAt(x, y);
            picture.values.insert(picture.values.end(), color.begin(), color.end());
        }
    }
    return picture;
}

// A sky, a meadow, and some things with edges.
lc::LightPicture ImagineScene(int width = 300, int height = 200)
{
    return Draw(width, height, [&](int column, int row) {
        const float x = (static_cast<float>(column) + 0.5f) / static_cast<float>(width);
        const float y = (static_cast<float>(row) + 0.5f) / static_cast<float>(height);
        const float details = std::sin(x * 71) * std::sin(y * 53 + 3 * x) + std::sin(x * 37 - y * 61) / 2;
        const float large = std::sin(x * 9 + 1) * std::cos(y * 7);
        const auto isIn = [&](float left, float top, float right, float bottom) {
            return x >= left && x < right && y >= top && y < bottom;
        };
        Color color =
            y < 0.55f ? Color{0.2f + 0.5f * y, 0.3f + 0.45f * y, 0.55f + 0.3f * y} : Color{0.14f, 0.2f, 0.08f};
        color = isIn(0.2f, 0.25f, 0.45f, 0.8f) ? Color{0.45f, 0.35f, 0.26f} : color;
        color = isIn(0.26f, 0.35f, 0.32f, 0.5f) ? Color{0.03f, 0.05f, 0.09f} : color;
        color = isIn(0.6f, 0.4f, 0.75f, 0.72f) ? Color{0.3f, 0.07f, 0.05f} : color;
        color = isIn(0.8f, 0.6f, 0.95f, 0.9f) ? Color{0.7f, 0.55f, 0.1f} : color;
        color = isIn(0.05f, 0.1f, 0.12f, 0.3f) ? Color{0.9f, 0.9f, 0.88f} : color;
        for (float& channel : color)
        {
            channel *= 1 + 0.12f * details + 0.15f * large;
        }
        return color;
    });
}

struct Camera
{
    std::array<double, 3> lens = {1, 0, 0};
    double darkness = 0; // of the corners, as a power of e
    Color sensitivity = {1, 1, 1};
    bool isGrey = false;

    // What is on the sensor when the photo is as it should be.
    lc::LightPicture See(const lc::LightPicture& scene) const
    {
        const double half = std::hypot(scene.width, scene.height) / 2;
        return Draw(scene.width, scene.height, [&](int column, int row) {
            const double x = (column + 0.5 - scene.width / 2.0) / half;
            const double y = (row + 0.5 - scene.height / 2.0) / half;
            const double distance = std::hypot(x, y);
            double inScene = distance;
            for (int i = 0; i < 30; ++i)
            {
                const double square = inScene * inScene;
                inScene = distance / (lens[0] + (lens[1] + lens[2] * square) * square);
            }
            const double stretch = distance > 0 ? inScene / distance : 1;
            Color color = ColorAt(scene, x * stretch * half + scene.width / 2.0 - 0.5,
                                  y * stretch * half + scene.height / 2.0 - 0.5);
            for (size_t channel = 0; channel < 3; ++channel)
            {
                color[channel] *=
                    sensitivity[channel] * static_cast<float>(0.7 * std::exp(-darkness * distance * distance));
            }
            return color;
        });
    }

    // More contrast, and stronger colours.
    lc::LightPicture Finish(const lc::LightPicture& scene) const
    {
        return Draw(scene.width, scene.height, [&](int column, int row) {
            Color color = ColorAt(scene, column, row);
            for (float& channel : color)
            {
                const float light = std::clamp(channel, 0.0f, 1.0f);
                channel = std::pow(light, 0.8f) / (std::pow(light, 0.8f) + 0.4f * std::pow(1 - light, 1.2f));
            }
            const float grey = 0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2];
            for (float& channel : color)
            {
                channel = std::clamp(isGrey ? grey : grey + (channel - grey) * 1.2f, 0.0f, 1.0f);
            }
            return color;
        });
    }
};

// A sensor that sees the same colours as a screen.
lc::SensorColors ScreenColors(bool isBalanced = true)
{
    return {.toWide = *lc::Invert(lc::WideToScreen()), .isBalanced = isBalanced};
}

lc::CameraLook FindLookOf(const Camera& camera, bool isBalanced = true)
{
    const lc::LightPicture scene = ImagineScene();
    return lc::FindLook(camera.See(scene), ScreenColors(isBalanced), camera.Finish(scene));
}

TEST(CameraLook, HasTheSameContrastAndColors)
{
    const lc::CameraLook look = FindLookOf({});
    EXPECT_TRUE(look.IsConvincing());
    EXPECT_FALSE(look.ChangesShape()) << ::testing::PrintToString(look.lens);
    EXPECT_LT(look.difference, 0.01);
    EXPECT_GT(look.likeness, 0.99);
    EXPECT_NEAR(look.GainAt(1), 1, 0.05);
    EXPECT_EQ(look.curve.front(), 0.0f);
    EXPECT_EQ(look.curve.back(), 1.0f);
    EXPECT_TRUE(std::ranges::is_sorted(look.curve)) << "nothing gets darker when there is more light";
}

TEST(CameraLook, CorrectsTheLens)
{
    for (const std::array<double, 3>& lens :
         {std::array{1.03, -0.12, 0.0}, std::array{0.96, 0.05, 0.0}, std::array{1.05, -0.25, 0.08}})
    {
        const Camera camera{.lens = lens, .darkness = 0.6};
        const lc::CameraLook look = FindLookOf(camera);
        EXPECT_TRUE(look.IsConvincing());
        EXPECT_TRUE(look.ChangesShape());
        EXPECT_LT(look.difference, 0.02);
        for (const double distance : {0.0, 0.3, 0.6, 0.9})
        {
            const double square = distance * distance;
            EXPECT_NEAR(look.ScaleAt(distance), lens[0] + (lens[1] + lens[2] * square) * square, 0.008) << distance;
        }
        EXPECT_NEAR(look.GainAt(0.8) / look.GainAt(0), std::exp(0.6 * 0.64), 0.12);
    }
}

// The oldest cameras did not write down what was white.
TEST(CameraLook, KnowsWhatIsWhite)
{
    const Camera camera{.sensitivity = {0.45f, 1.0f, 0.7f}};
    const lc::CameraLook look = FindLookOf(camera, false);
    EXPECT_LT(look.difference, 0.02);
    EXPECT_NEAR(look.balance[0] / look.balance[1], 1 / 0.45, 0.2);
    EXPECT_NEAR(look.balance[2] / look.balance[1], 1 / 0.7, 0.15);
    // If they did, it is right, and only small changes are possible.
    EXPECT_NEAR(FindLookOf(camera).balance[0], 1, 0.11);
}

// Unless it is not: somebody may have told the camera to leave the light of a lamp as yellow as it is.
TEST(CameraLook, FindsOutThatWhiteWasSomethingElse)
{
    const lc::LightPicture scene = ImagineScene();
    const Camera camera{.sensitivity = {0.25f, 1.0f, 4.0f}};
    lc::SensorColors colors = ScreenColors();
    colors.brightest = {4, 4, 4};
    const lc::CameraLook look = lc::FindLook(camera.See(scene), colors, camera.Finish(scene));
    EXPECT_LT(look.difference, 0.02);
    EXPECT_NEAR(look.balance[0] / look.balance[1], 4, 0.6);
    EXPECT_NEAR(look.balance[2] / look.balance[1], 0.25, 0.04);
}

// A sensor does not get as far with every colour. If the others went on, clouds would become pink.
TEST(CameraLook, ShowsWhatIsTooBrightInWhite)
{
    const lc::LightPicture scene = ImagineScene();
    const Camera camera;
    lc::LightPicture sensor = camera.See(scene);
    lc::LightPicture finished = camera.Finish(scene);
    lc::SensorColors colors = ScreenColors();
    colors.brightest = {1.9f, 1, 1.6f};
    constexpr int kTop = 60;
    for (size_t i = 0; i < size_t{3} * kTop * scene.width; ++i)
    {
        sensor.values[i] = colors.brightest[i % 3];
        finished.values[i] = 1;
    }
    const lc::CameraLook look = lc::FindLook(sensor, colors, finished);
    EXPECT_LT(look.difference, 0.02);
    for (size_t channel = 0; channel < 3; ++channel)
    {
        EXPECT_NEAR(look.balance[channel], 1, 0.08);
        const auto row = std::span(look.colors).subspan(3 * channel, 3);
        EXPECT_NEAR(row[0] + row[1] + row[2], 1, 0.03) << "white is white";
    }
}

// Where a camera makes something else of one colour than of the others, what is known contradicts itself. If the curve
// had a step there, everybody would see it in a sky with a little noise.
TEST(CameraLook, HasNoSteps)
{
    const lc::LightPicture scene = ImagineScene();
    const Camera camera;
    lc::LightPicture finished = camera.Finish(scene);
    for (size_t i = 0; i < finished.values.size(); i += 3)
    {
        const bool isBlue = scene.values[i + 2] > 1.2f * scene.values[i];
        std::for_each_n(&finished.values[i], 3, [&](float& light) { light *= isBlue ? 0.5f : 1.0f; });
    }
    const lc::CameraLook look = lc::FindLook(camera.See(scene), ScreenColors(), finished);
    ASSERT_GE(look.curve.size(), 2u);
    constexpr int kLevels = 256;
    const auto levelOf = [&](int level) { // as the numbers for a screen
        const double light = std::pow(static_cast<double>(level) / (kLevels - 1), 2.2);
        const auto place = static_cast<size_t>(light * static_cast<double>(look.curve.size() - 1) + 0.5);
        return std::pow(look.curve[place], 1 / 2.2) * (kLevels - 1);
    };
    for (int level = 32; level + 4 < kLevels; ++level)
    {
        EXPECT_LT(levelOf(level + 4) - levelOf(level), 4 * 5) << level;
    }
}

TEST(CameraLook, DoesNotMindBlackBars)
{
    const lc::LightPicture scene = ImagineScene();
    const Camera camera{.lens = {1.02, -0.08, 0}};
    lc::LightPicture finished = camera.Finish(scene);
    const size_t bar = size_t{3} * scene.width * 25;
    finished.values.insert(finished.values.begin(), bar, 0.0f);
    finished.values.insert(finished.values.end(), bar, 0.0f);
    finished.height += 50;
    const lc::CameraLook look = lc::FindLook(camera.See(scene), ScreenColors(), finished);
    EXPECT_LT(look.difference, 0.02);
    EXPECT_NEAR(look.ScaleAt(0.8), 1.02 - 0.08 * 0.64, 0.008);
}

TEST(CameraLook, LeavesPhotosGreyThatAreMeantToBe)
{
    const lc::CameraLook look = FindLookOf({.isGrey = true});
    EXPECT_LT(look.difference, 0.03);
    for (size_t i = 0; i < 3; ++i)
    {
        EXPECT_NEAR(look.colors[i], look.colors[3 + i], 1e-9);
        EXPECT_NEAR(look.colors[i], look.colors[6 + i], 1e-9);
    }
}

TEST(CameraLook, IsNotFoundInAnotherPhoto)
{
    const lc::LightPicture scene = ImagineScene();
    const lc::LightPicture other = Draw(300, 200, [](int x, int y) {
        const bool isBright = (x / 25 + y / 25) % 2 == 0;
        return isBright ? Color{0.8f, 0.3f, 0.6f} : Color{0.1f, 0.4f, 0.05f};
    });
    EXPECT_FALSE(lc::FindLook(Camera{}.See(scene), ScreenColors(), other).IsConvincing());
}

TEST(CameraLook, SurvivesPicturesWithNothingInThem)
{
    const lc::LightPicture scene = ImagineScene();
    for (const float light : {0.0f, 0.3f, 1.0f})
    {
        const lc::LightPicture empty = Draw(60, 40, [&](int, int) { return Color{light, light, light}; });
        for (const auto& [sensor, finished] :
             {std::pair(&empty, &empty), std::pair(&scene, &empty), std::pair(&empty, &scene)})
        {
            const lc::CameraLook look = lc::FindLook(*sensor, ScreenColors(), *finished);
            EXPECT_TRUE(std::isfinite(look.likeness) && std::isfinite(look.difference));
            EXPECT_TRUE(std::ranges::all_of(look.lens, [](double number) { return std::isfinite(number); }));
            EXPECT_TRUE(std::ranges::all_of(look.colors, [](double number) { return std::isfinite(number); }));
        }
    }
    const lc::LightPicture tiny = Draw(3, 2, [](int, int) { return Color{}; });
    EXPECT_FALSE(lc::FindLook(tiny, ScreenColors(), scene).IsConvincing());
}

lc::FramePtr ToFrame(const lc::LightPicture& picture)
{
    lc::FramePtr frame = lc::AllocateFrame();
    frame->format = AV_PIX_FMT_BGR0;
    frame->width = picture.width;
    frame->height = picture.height;
    lc::ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    for (int y = 0; y < picture.height; ++y)
    {
        for (int x = 0; x < picture.width; ++x)
        {
            const float* color = &picture.values[size_t{3} * (y * picture.width + x)];
            uint8_t* pixel = frame->data[0] + ptrdiff_t{frame->linesize[0]} * y + ptrdiff_t{4} * x;
            for (int channel = 0; channel < 3; ++channel)
            {
                pixel[2 - channel] = static_cast<uint8_t>(std::clamp(color[channel], 0.0f, 1.0f) * 255 + 0.5f);
            }
            pixel[3] = 255;
        }
    }
    return frame;
}

std::vector<uint8_t> ToPixels(const AVFrame& frame)
{
    std::vector<uint8_t> pixels;
    for (int y = 0; y < frame.height; ++y)
    {
        const uint8_t* row = frame.data[0] + ptrdiff_t{frame.linesize[0]} * y;
        pixels.insert(pixels.end(), row, row + ptrdiff_t{4} * frame.width);
    }
    return pixels;
}

TEST(CameraLook, MovesEverythingToWhereItBelongs)
{
    const lc::LightPicture scene = ImagineScene(600, 400);
    const Camera camera{.lens = {1.02, -0.09, 0.01}};
    lc::LightPicture bent = camera.See(scene);
    std::ranges::for_each(bent.values, [](float& light) { light /= 0.7f; });
    lc::CameraLook look;
    const std::vector<uint8_t> before = ToPixels(*ToFrame(bent));
    EXPECT_EQ(ToPixels(*lc::Straighten(*ToFrame(bent), look)), before);
    look.lens = camera.lens;
    const std::vector<uint8_t> expected = ToPixels(*ToFrame(scene));
    EXPECT_LT(Psnr(before, expected), 28.0);
    EXPECT_GE(Psnr(ToPixels(*lc::Straighten(*ToFrame(bent), look)), expected), 32.0);
}

lc::LightPicture AddNoise(lc::LightPicture picture, float amount)
{
    std::mt19937 random(1);
    std::normal_distribution<float> noise(0, amount);
    std::ranges::for_each(picture.values, [&](float& light) { light += noise(random); });
    return picture;
}

TEST(Noise, IsRemoved)
{
    const lc::LightPicture scene = ImagineScene(900, 600);
    const std::vector<uint8_t> clean = ToPixels(*ToFrame(scene));
    const lc::FramePtr noisy = ToFrame(AddNoise(scene, 0.06f));
    const lc::FramePtr better = lc::ReduceNoise(*noisy);
    ASSERT_NE(better, nullptr);
    EXPECT_GE(Psnr(ToPixels(*better), clean), Psnr(ToPixels(*noisy), clean) + 5);
}

TEST(Noise, IsNotFoundWhereThereIsNone)
{
    const lc::LightPicture scene = ImagineScene(900, 600);
    EXPECT_EQ(lc::ReduceNoise(*ToFrame(scene)), nullptr);
    EXPECT_EQ(lc::ReduceNoise(*ToFrame(AddNoise(scene, 0.004f))), nullptr) << "nobody sees that";
    // Leaves and hair are not noise.
    const lc::LightPicture fine = Draw(900, 600, [](int x, int y) {
        const float light =
            0.4f + 0.2f * std::sin(static_cast<float>(x) * 1.1f) * std::sin(static_cast<float>(y) * 0.9f + x * 0.3f);
        return Color{light, light, light * 0.9f};
    });
    EXPECT_EQ(lc::ReduceNoise(*ToFrame(fine)), nullptr);
}

// Every pixel of a sensor only sees one colour. The missing ones are guessed.
TEST(Negative, KnowsThePatternsOfAllMakers)
{
    const lc::LightPicture scene = ImagineScene(360, 240);
    constexpr std::array<uint8_t, 36> kFujifilm = {1, 2, 1, 1, 0, 1, 0, 1, 0, 2, 1, 2, 1, 2, 1, 1, 0, 1,
                                                   1, 0, 1, 1, 2, 1, 2, 1, 2, 0, 1, 0, 1, 0, 1, 1, 2, 1};
    lc::MosaicPattern bayer{.size = 2};
    std::ranges::copy(std::array<uint8_t, 4>{1, 0, 2, 1}, bayer.colors.begin());
    const Color neutral = {0.5f, 1.0f, 0.7f};
    for (const lc::MosaicPattern& pattern : {bayer, lc::MosaicPattern{.size = 6, .colors = kFujifilm}})
    {
        lc::SensorPicture seen{
            .width = scene.width,
            .height = scene.height,
            .isMosaic = true,
            .mosaic = pattern,
            .neutral = neutral,
            .toScreen = {1, 0, 0, 0, 1, 0, 0, 0, 1},
            .isBalanced = true,
        };
        for (int y = 0; y < scene.height; ++y)
        {
            for (int x = 0; x < scene.width; ++x)
            {
                const auto color = static_cast<size_t>(pattern.At(y, x));
                const float light = scene.values[size_t{3} * (y * scene.width + x) + color] * neutral[color];
                seen.values.push_back(static_cast<uint16_t>(light * 65535 + 0.5f));
            }
        }
        lc::Negative negative(std::move(seen));
        const lc::LightPicture reduced = negative.Shrink(60);
        EXPECT_EQ(reduced.width, 60);
        EXPECT_NEAR(ColorAt(reduced, 5, 10)[0], ColorAt(scene, 32.5, 62.5)[0], 0.05);

        // With a curve that changes nothing, the photo has to look like the scene.
        lc::CameraLook look;
        for (int i = 0; i <= 1000; ++i)
        {
            look.curve.push_back(static_cast<float>(i) / 1000);
        }
        negative.SetLook(look);
        lc::LightPicture onScreen = scene;
        for (float& light : onScreen.values)
        {
            light = light <= 0.0031308f ? light * 12.92f : 1.055f * std::pow(light, 1 / 2.4f) - 0.055f;
        }
        const lc::FramePtr photo = negative.Develop(0, true);
        EXPECT_GE(Psnr(ToPixels(*photo), ToPixels(*ToFrame(onScreen))), 31.0) << pattern.size;
        const lc::FramePtr smaller = negative.Develop(60, true);
        EXPECT_GE(std::max(smaller->width, smaller->height), 60);
        EXPECT_LE(std::max(smaller->width, smaller->height), 180);
    }
}

// Clouds that are too bright for the sensor, which gets further with some colours than with others.
TEST(Negative, ShowsNoColorsThatAreNotThere)
{
    constexpr int kSide = 64;
    lc::MosaicPattern bayer{.size = 2};
    std::ranges::copy(std::array<uint8_t, 4>{0, 1, 1, 2}, bayer.colors.begin());
    const Color neutral = {0.5f, 1.0f, 0.7f};
    lc::SensorPicture seen{
        .width = kSide,
        .height = kSide,
        .isMosaic = true,
        .mosaic = bayer,
        .neutral = neutral,
        .toScreen = {1, 0, 0, 0, 1, 0, 0, 0, 1},
        .isBalanced = true,
    };
    for (int y = 0; y < kSide; ++y)
    {
        for (int x = 0; x < kSide; ++x)
        {
            const float wave = std::sin(static_cast<float>(x) * 0.5f + static_cast<float>(y) * 0.2f);
            const float light = (0.9f + 0.8f * wave) * neutral[static_cast<size_t>(bayer.At(y, x))];
            seen.values.push_back(static_cast<uint16_t>(std::min(light, 1.0f) * 65535));
        }
    }
    const lc::FramePtr photo = lc::Negative(std::move(seen)).Develop(0, true);
    const std::vector<uint8_t> pixels = ToPixels(*photo);
    double sum = 0;
    int highest = 0;
    for (size_t i = 0; i < pixels.size(); i += 4)
    {
        const auto [least, most] = std::minmax({pixels[i], pixels[i + 1], pixels[i + 2]});
        sum += most - least;
        highest = std::max(highest, most - least);
    }
    EXPECT_LT(sum / (kSide * kSide), 4);
    EXPECT_LT(highest, 60);
}

// In a damaged file, white can be so close to nothing that nobody can divide by it.
TEST(Negative, WhatIsNoNumberIsBlack)
{
    constexpr int kSide = 16;
    for (const bool isMosaic : {true, false})
    {
        lc::MosaicPattern bayer{.size = 2};
        std::ranges::copy(std::array<uint8_t, 4>{0, 1, 1, 2}, bayer.colors.begin());
        lc::SensorPicture seen{
            .width = kSide,
            .height = kSide,
            .isMosaic = isMosaic,
            .mosaic = bayer,
            .neutral = {0, 1, 1},
            .toScreen = {1, 0, 0, 0, 1, 0, 0, 0, 1},
            .isBalanced = true,
        };
        seen.values.resize(size_t{kSide} * kSide * (isMosaic ? 1 : 3));
        const std::vector<uint8_t> pixels = ToPixels(*lc::Negative(std::move(seen)).Develop(0, true));
        for (size_t i = 0; i < pixels.size(); ++i)
        {
            ASSERT_EQ(pixels[i], i % 4 == 3 ? 255 : 0) << isMosaic;
        }
    }
}

std::unique_ptr<lc::InputStream> OpenMemory(std::span<const uint8_t> data)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);
    return lc::InputStream::Create(stream.get());
}

TEST(SensorPhoto, IsReadAsItIs)
{
    const std::vector<uint8_t> file = ReadFile(MediaPath("picture-camera.dng"));
    const auto input = OpenMemory(file);
    avio_seek(input->Context(), 1000, SEEK_SET); // it may have been used before
    const lc::SensorPhoto photo(*input);
    EXPECT_EQ(photo.Width(), 360);
    EXPECT_EQ(photo.Height(), 480);
    EXPECT_EQ(photo.Orientation(), 6);
    const lc::SensorPicture picture = photo.Read();
    ASSERT_EQ(picture.values.size(), size_t{360} * 480);
    EXPECT_TRUE(picture.isMosaic);
    EXPECT_TRUE(picture.isBalanced);
    EXPECT_NEAR(picture.neutral[0], 0.55f, 0.01f);
    EXPECT_EQ(picture.neutral[1], 1.0f);
    EXPECT_NEAR(picture.neutral[2], 0.65f, 0.01f);
    EXPECT_EQ(photo.Read().values, picture.values);
}

TEST(SensorPhoto, IsNotFoundInOtherFiles)
{
    for (const char* name : {"picture.png", "picture.heic", "generate.ps1", "picture-phone.dng"})
    {
        const std::vector<uint8_t> file = ReadFile(MediaPath(name));
        EXPECT_THROW(lc::SensorPhoto(*OpenMemory(file)), wil::ResultException) << name;
    }
}

// The photo in most files is small, and ours has to look like it. Only the details are new.
TEST(RawPhoto, LooksLikeTheSmallOneOfTheCamera)
{
    const std::vector<uint8_t> file = ReadFile(MediaPath("picture-camera.dng"));
    lc::RawPhotoReader reader(OpenMemory(file));
    EXPECT_EQ(reader.Width(), 480);
    EXPECT_EQ(reader.Height(), 360);
    const lc::Picture finished = reader.Decode(240);
    ASSERT_EQ(finished.width, 240);
    ASSERT_EQ(finished.height, 180);
    const lc::Picture large = reader.Decode();
    ASSERT_EQ(large.width, 480);
    ASSERT_EQ(large.height, 360);
    std::vector<uint8_t> half;
    const size_t stride = size_t{4} * large.width;
    for (size_t i = 0; i < finished.pixels.size(); ++i)
    {
        const uint8_t* place =
            large.pixels.data() + i / 4 / finished.width * 2 * stride + i / 4 % finished.width * 8 + i % 4;
        half.push_back(static_cast<uint8_t>((place[0] + place[4] + place[stride] + place[stride + 4] + 2) / 4));
    }
    EXPECT_GE(Psnr(half, finished.pixels), 31.0);
    // Whoever wants a thumbnail does not have to wait for all this.
    EXPECT_EQ(lc::RawPhotoReader(OpenMemory(file), 240).Width(), 240);
    EXPECT_EQ(lc::RawPhotoReader(OpenMemory(file), 256).Width(), 480);
}

// A small JPEG in a raw file can be a placeholder. Its Exif directory can still point to a real thumbnail.
std::vector<uint8_t> RawWithThumbnail(bool littleEndian, int side, uint16_t turn, const std::string& miniature,
                                      int extraBytes = 0)
{
    lc::TiffWriter writer(littleEndian);
    const uint32_t first = writer.AddDirectory({writer.Short(274, 1)});
    // Eight header bytes, then the two directories with one and four inline fields respectively.
    constexpr uint32_t kStart = 8 + (2 + 12 + 4) + (2 + 4 * 12 + 4);
    const uint32_t size = static_cast<uint32_t>(static_cast<int>(miniature.size()) + extraBytes);
    const uint32_t next = writer.AddDirectory(
        {writer.Short(259, 6), writer.Short(274, turn), writer.Link(513, kStart), writer.Link(514, size)});
    const auto link = writer.Link(0, next);
    std::vector<uint8_t> metadata = writer.Finish(first);
    std::ranges::copy(link.bytes, metadata.begin() + first + 2 + 12);
    EXPECT_EQ(metadata.size(), kStart);
    std::string app("Exif\0\0", 6);
    app.append(metadata.begin(), metadata.end());
    app += miniature;
    const auto length = static_cast<uint16_t>(app.size() + 2);
    std::string picture = MakeJpeg(0xffffff, side, side);
    picture.insert(2, "\xff\xe1" + Bytes(_byteswap_ushort(length)) + app);
    std::string file = "FUJIFILMCCD-RAW ";
    file.resize(84);
    file += Bytes(_byteswap_ulong(148)) + Bytes(_byteswap_ulong(static_cast<uint32_t>(picture.size())));
    file.resize(148);
    file += picture;
    return {file.begin(), file.end()};
}

TEST(RawPhoto, UsesTheDeclaredThumbnailInsteadOfATinyPlaceholder)
{
    for (bool littleEndian : {false, true})
    {
        std::string miniature = MakeJpeg(0x00ff00, 160, 120);
        if (littleEndian)
        {
            miniature.append(9, '\0'); // as in a Fujifilm file
        }
        const auto data = RawWithThumbnail(littleEndian, 8, 6, miniature);
        lc::RawPhotoReader reader(OpenMemory(data), 256);
        const auto preview = reader.Decode(256);
        ASSERT_EQ(preview.width, 120);
        ASSERT_EQ(preview.height, 160);
        EXPECT_LT(preview.pixels[0], 8);
        EXPECT_GT(preview.pixels[1], 245);
        EXPECT_LT(preview.pixels[2], 8);
        const auto scaled = reader.Decode(80);
        EXPECT_EQ(scaled.width, 60);
        EXPECT_EQ(scaled.height, 80);
        const auto full = reader.Decode();
        EXPECT_EQ(full.width, 8);
        EXPECT_EQ(full.height, 8);
        EXPECT_GT(full.pixels[0], 245);
    }
}

TEST(RawPhoto, ExifThumbnailMustFitAndMustNotReplaceANormalPhoto)
{
    const auto expectOriginal = [](const std::string& miniature, int extraBytes) {
        const auto data = RawWithThumbnail(true, 8, 1, miniature, extraBytes);
        const auto picture = lc::RawPhotoReader(OpenMemory(data), 128).Decode(128);
        EXPECT_EQ(picture.width, 8);
        EXPECT_EQ(picture.height, 8);
        EXPECT_GT(picture.pixels[0], 245);
    };
    const std::string green = MakeJpeg(0x00ff00, 160, 120);
    expectOriginal(green, -5);                         // missing the end marker
    expectOriginal(green, 1);                          // outside the Exif segment
    expectOriginal(green + "x", 0);                    // not padding
    expectOriginal(MakeJpeg(0x00ff00, 1100, 1024), 0); // too large for a thumbnail
    const auto normal = RawWithThumbnail(false, 64, 1, green);
    const auto picture = lc::RawPhotoReader(OpenMemory(normal), 256).Decode(256);
    EXPECT_EQ(picture.width, 64);
    EXPECT_EQ(picture.height, 64);
    EXPECT_GT(picture.pixels[0], 245);
}

TEST(RawPhoto, SurvivesDamage)
{
    const std::vector<uint8_t> original = ReadFile(MediaPath("picture-camera.dng"));
    std::mt19937 random(1);
    for (int i = 0; i < 40; ++i)
    {
        std::vector<uint8_t> file = original;
        for (int change = 0; change < 6; ++change)
        {
            const size_t area = change % 2 == 0 ? 1200 : file.size();
            file[random() % area] = static_cast<uint8_t>(random());
        }
        if (i % 4 == 0)
        {
            file.resize(random() % file.size());
        }
        try
        {
            lc::RawPhotoReader reader(OpenMemory(file));
            const lc::Picture picture = reader.Decode();
            EXPECT_EQ(picture.width, reader.Width());
            EXPECT_EQ(picture.height, reader.Height());
        }
        catch (const std::exception&) // it may be refused
        {
        }
    }
}

} // namespace
} // namespace lctest
