// Puts HEIF files together that no phone writes, to see whether everything in them is understood: images that are cut,
// turned, made of others, or stored in an unusual way. The coded pictures come from the other samples.

#include "pch.h"

#include "common/guids.h"
#include "common/input_stream.h"
#include "image/heif_file.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <propsys.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wincodec.h>

#include <random>

namespace lctest
{
namespace
{

using Bytes = std::vector<uint8_t>;

constexpr int kWidth = 320; // of the picture in the samples
constexpr int kHeight = 240;

// --- Writing files -------------------------------------------------------------------------------------------------

void Append(Bytes& data, uint64_t number, size_t bytes)
{
    for (size_t i = bytes; i-- > 0;)
    {
        data.push_back(static_cast<uint8_t>(number >> 8 * i));
    }
}

void Append(Bytes& data, std::string_view text)
{
    data.insert(data.end(), text.begin(), text.end());
}

void Append(Bytes& data, std::span<const uint8_t> more)
{
    data.insert(data.end(), more.begin(), more.end());
}

Bytes Box(std::string_view name, std::span<const uint8_t> content)
{
    Bytes box;
    Append(box, content.size() + 8, 4);
    Append(box, name);
    Append(box, content);
    return box;
}

// Several numbers of the same size.
Bytes Numbers(std::initializer_list<int64_t> numbers, size_t bytes = 4)
{
    Bytes data;
    for (const int64_t number : numbers)
    {
        Append(data, static_cast<uint64_t>(number), bytes);
    }
    return data;
}

struct Property
{
    std::string name;
    Bytes content;
};

struct Item
{
    std::string type;
    Bytes data;
    std::vector<Property> properties;
    bool isInStructure = false; // the data is there, and not in a box of its own
    size_t pieces = 1;
    bool isOpenEnded = false; // nobody says where the last piece ends
};

struct Link
{
    std::string name;
    size_t source = 0;
    std::vector<size_t> targets;
};

// The number of an item is its place, counted from one.
struct Description
{
    std::vector<Item> items;
    std::vector<Link> links;
    size_t primary = 1;
    bool hasWideNumbers = false; // for files with very many items
    bool hasLargeBox = false;    // one whose size could be more than 4 GiB
};

Bytes WriteHeif(const Description& description)
{
    const bool isWide = description.hasWideNumbers;
    const size_t idSize = isWide ? 4 : 2;
    const auto version = [&](uint64_t normal, uint64_t wide) {
        return Numbers({static_cast<int64_t>(isWide ? wide : normal) << 24});
    };

    Bytes items = version(0, 1);
    Append(items, description.items.size(), idSize);
    Bytes properties;
    Bytes associations = Numbers({isWide ? 1 << 24 | 1 : 0, static_cast<int64_t>(description.items.size())});
    Bytes structureData;
    Bytes mediaData;
    size_t count = 0;
    for (size_t i = 0; i < description.items.size(); ++i)
    {
        const Item& item = description.items[i];
        Bytes entry = version(2, 3);
        Append(entry, i + 1, idSize);
        Append(entry, 0, 2);
        Append(entry, item.type);
        Append(entry, 0, 1); // it has no name
        Append(items, Box("infe", entry));

        Append(associations, i + 1, idSize);
        Append(associations, item.properties.size(), 1);
        for (const Property& property : item.properties)
        {
            Append(properties, Box(property.name, property.content));
            Append(associations, ++count, isWide ? 2 : 1);
        }
        Append(item.isInStructure ? structureData : mediaData, item.data);
    }

    // The places of the data depend on the size of everything before, so this is done twice.
    const auto build = [&](size_t mediaPosition) {
        Bytes locations = version(1, 2);
        Append(locations, 0x4440, 2); // the numbers have four bytes
        Append(locations, description.items.size(), idSize);
        size_t structurePosition = 0;
        for (size_t i = 0; i < description.items.size(); ++i)
        {
            const Item& item = description.items[i];
            size_t& position = item.isInStructure ? structurePosition : mediaPosition;
            Append(locations, i + 1, idSize);
            Append(locations, item.isInStructure ? 1 : 0, 2);
            Append(locations, 0, 2);
            const size_t base = position / 2;
            Append(locations, base, 4);
            Append(locations, item.pieces, 2);
            for (size_t piece = 0; piece < item.pieces; ++piece)
            {
                const size_t begin = item.data.size() * piece / item.pieces;
                const size_t end = item.data.size() * (piece + 1) / item.pieces;
                Append(locations, position + begin - base, 4);
                Append(locations, item.isOpenEnded && piece + 1 == item.pieces ? 0 : end - begin, 4);
            }
            position += item.data.size();
        }
        Bytes references = version(0, 1);
        for (const Link& link : description.links)
        {
            Bytes content;
            Append(content, link.source, idSize);
            Append(content, link.targets.size(), 2);
            for (const size_t target : link.targets)
            {
                Append(content, target, idSize);
            }
            Append(references, Box(link.name, content));
        }
        Bytes primary = version(0, 1);
        Append(primary, description.primary, idSize);

        Bytes structure = Numbers({0});
        Append(structure, Box("hdlr", Numbers({0, 0x70696374, 0, 0, 0, 0})));
        Append(structure, Box("pitm", primary));
        Append(structure, Box("iloc", locations));
        Append(structure, Box("iinf", items));
        Append(structure, Box("iref", references));
        Bytes all = Box("ipco", properties);
        Append(all, Box("ipma", associations));
        Append(structure, Box("iprp", all));
        Append(structure, Box("idat", structureData));
        Bytes file = Box("ftyp", Bytes{'m', 'i', 'f', '1', 0, 0, 0, 0, 'm', 'i', 'f', '1', 'h', 'e', 'i', 'c'});
        if (description.hasLargeBox)
        {
            Append(file, 1, 4);
            Append(file, "free");
            Append(file, 16 + 5, 8);
            Append(file, "empty");
        }
        Append(file, Box("meta", structure));
        return file;
    };
    Bytes file = build(build(0).size() + 8);
    Append(file, Box("mdat", mediaData));
    return file;
}

Property SizeOf(int width, int height)
{
    return {"ispe", Numbers({0, width, height})};
}

// Leaves a part of a picture. The place of the middle is given in halves of a pixel.
Property CutOut(int fullWidth, int fullHeight, int left, int top, int width, int height)
{
    return {"clap", Numbers({width, 1, height, 1, 2 * left + width - fullWidth, 2, 2 * top + height - fullHeight, 2})};
}

Property TurnLeft(int quarters)
{
    return {"irot", {static_cast<uint8_t>(quarters)}};
}

Property Mirror(bool leftForRight)
{
    return {"imir", {static_cast<uint8_t>(leftForRight)}};
}

Property Colors(int primaries, int transfer, int matrix, bool isFullRange)
{
    Bytes content{'n', 'c', 'l', 'x'};
    Append(content, Numbers({primaries, transfer, matrix}, 2));
    content.push_back(isFullRange ? 0x80 : 0);
    return {"colr", content};
}

// The picture of a sample, or what says how opaque it is.
Item TakeFrom(const std::string& name, bool opacity = false)
{
    const Bytes data = ReadFile(MediaPath(name));
    const auto input = lc::InputStream::Create(StreamFromMemory(data).get());
    lc::HeifFile file(*input);
    const lc::HeifItem* source = file.Primary();
    THROW_HR_IF_NULL(E_UNEXPECTED, source);
    if (opacity)
    {
        source = file.SourcesOf(*source, lc::HeifName("auxl")).at(0);
    }
    const auto toText = [](uint32_t number) {
        const Bytes bytes = Numbers({number});
        return std::string(bytes.begin(), bytes.end());
    };
    Item item{.type = toText(source->type), .data = file.ReadData(*source)};
    for (const lc::HeifBox& property : source->properties)
    {
        const std::string kind = toText(property.name);
        if (kind == "hvcC" || kind == "av1C" || kind == "ispe" || kind == "auxC" || kind == "colr")
        {
            item.properties.push_back({kind, Bytes(property.data.begin(), property.data.end())});
        }
    }
    return item;
}

// Compressed pictures of a film, and the configuration of the decoder.
struct Film
{
    explicit Film(const std::string& name) : data(ReadFile(MediaPath(name)))
    {
        const auto input = lc::InputStream::Create(StreamFromMemory(data).get());
        const auto context = lc::OpenContainer(*input, L"film.mp4");
        const AVCodecParameters& parameters = *context->streams[0]->codecpar;
        configuration.assign(parameters.extradata, parameters.extradata + parameters.extradata_size);
        const lc::PacketPtr packet = lc::AllocatePacket();
        while (av_read_frame(context.get(), packet.get()) >= 0)
        {
            pictures.emplace_back(packet->data, packet->data + packet->size);
            av_packet_unref(packet.get());
        }
    }

    Bytes data;
    Bytes configuration;
    std::vector<Bytes> pictures;
};

// --- Reading them --------------------------------------------------------------------------------------------------

struct Bitmap
{
    int width = 0;
    int height = 0;
    Bytes pixels; // blue, green, red, opacity

    const uint8_t* At(int x, int y) const { return pixels.data() + size_t{4} * (size_t{1} * y * width + x); }
    uint8_t* At(int x, int y) { return pixels.data() + size_t{4} * (size_t{1} * y * width + x); }
};

IWICImagingFactory* ImagingFactory()
{
    static const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    return factory.get();
}

Bitmap ReadPixels(IWICBitmapSource* source)
{
    wil::com_ptr<IWICBitmapSource> converted;
    THROW_IF_FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, source, &converted));
    UINT width = 0;
    UINT height = 0;
    THROW_IF_FAILED(converted->GetSize(&width, &height));
    Bitmap bitmap{static_cast<int>(width), static_cast<int>(height), Bytes(size_t{4} * width * height)};
    THROW_IF_FAILED(
        converted->CopyPixels(nullptr, 4 * width, static_cast<UINT>(bitmap.pixels.size()), bitmap.pixels.data()));
    return bitmap;
}

wil::com_ptr<IStream> ToStream(std::span<const uint8_t> data)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);
    return stream;
}

wil::com_ptr<IWICBitmapFrameDecode> Open(std::span<const uint8_t> file)
{
    const auto decoder = CreateComponent<IWICBitmapDecoder>(lc::CLSID_ImageDecoder);
    THROW_IF_FAILED(decoder->Initialize(ToStream(file).get(), WICDecodeMetadataCacheOnDemand));
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    THROW_IF_FAILED(decoder->GetFrame(0, &frame));
    return frame;
}

Bitmap Show(const Description& description)
{
    return ReadPixels(Open(WriteHeif(description)).get());
}

Bitmap MakeThumbnail(std::span<const uint8_t> file, UINT size)
{
    const auto provider = CreateComponent<IThumbnailProvider>(lc::CLSID_ThumbnailProvider);
    THROW_IF_FAILED(provider.query<IInitializeWithStream>()->Initialize(ToStream(file).get(), STGM_READ));
    wil::unique_hbitmap handle;
    WTS_ALPHATYPE type = WTSAT_UNKNOWN;
    THROW_IF_FAILED(provider->GetThumbnail(size, &handle, &type));
    wil::com_ptr<IWICBitmap> bitmap;
    THROW_IF_FAILED(ImagingFactory()->CreateBitmapFromHBITMAP(
        handle.get(), nullptr, type == WTSAT_ARGB ? WICBitmapUsePremultipliedAlpha : WICBitmapIgnoreAlpha, &bitmap));
    return ReadPixels(bitmap.get());
}

// What the picture in the samples looks like. Its decoder comes with Windows.
const Bitmap& Original()
{
    static const Bitmap original = [] {
        wil::com_ptr<IWICBitmapDecoder> decoder;
        THROW_IF_FAILED(ImagingFactory()->CreateDecoderFromFilename(
            MediaPath("picture.png").c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder));
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        THROW_IF_FAILED(decoder->GetFrame(0, &frame));
        return ReadPixels(frame.get());
    }();
    return original;
}

// Builds a picture from the places its pixels had in another one.
template <typename Origin>
Bitmap Rearranged(const Bitmap& source, int width, int height, Origin origin)
{
    Bitmap result{width, height, Bytes(size_t{4} * width * height)};
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const auto [sourceX, sourceY] = origin(x, y);
            std::copy_n(source.At(sourceX, sourceY), 4, result.At(x, y));
        }
    }
    return result;
}

Bitmap Part(const Bitmap& source, int left, int top, int width, int height)
{
    return Rearranged(source, width, height, [&](int x, int y) { return std::pair(x + left, y + top); });
}

Bitmap Turned(const Bitmap& source, int quartersLeft)
{
    Bitmap result = source;
    for (int i = 0; i < quartersLeft; ++i)
    {
        const Bitmap before = result;
        result = Rearranged(before, before.height, before.width,
                            [&](int x, int y) { return std::pair(before.width - 1 - y, x); });
    }
    return result;
}

Bitmap Mirrored(const Bitmap& source, bool leftForRight)
{
    return Rearranged(source, source.width, source.height, [&](int x, int y) {
        return std::pair(leftForRight ? source.width - 1 - x : x, leftForRight ? y : source.height - 1 - y);
    });
}

void ExpectSame(const Bitmap& actual, const Bitmap& expected, double similarity = 32)
{
    ASSERT_EQ(actual.width, expected.width);
    ASSERT_EQ(actual.height, expected.height);
    EXPECT_GE(Psnr(actual.pixels, expected.pixels), similarity);
}

Item PlainPicture()
{
    static const Item picture = TakeFrom("picture.heic");
    return picture;
}

Item With(Item item, std::initializer_list<Property> properties)
{
    item.properties.insert(item.properties.end(), properties);
    return item;
}

Item WithoutColors(Item item)
{
    std::erase_if(item.properties, [](const Property& property) { return property.name == "colr"; });
    return item;
}

// An item that has no picture of its own.
Item Derived(const std::string& type, Bytes data, int width, int height)
{
    return {.type = type, .data = std::move(data), .properties = {SizeOf(width, height)}, .isInStructure = true};
}

// --- Cutting and turning --------------------------------------------------------------------------------------------

TEST(Heif, CutsPictures)
{
    struct Case
    {
        int left;
        int top;
        int width;
        int height;
    };
    for (const Case& test :
         {Case{100, 40, 160, 120}, Case{0, 0, 161, 99}, Case{120, 100, 200, 140}, Case{60, 60, 1, 1}})
    {
        SCOPED_TRACE(::testing::Message()
                     << test.width << "x" << test.height << " at " << test.left << ", " << test.top);
        const Property cut = CutOut(kWidth, kHeight, test.left, test.top, test.width, test.height);
        const Bitmap expected = Part(Original(), test.left, test.top, test.width, test.height);
        ExpectSame(Show({.items = {With(PlainPicture(), {cut})}}), expected, 30);
    }
}

TEST(Heif, ShowsEverythingWhenTheCutIsWrong)
{
    const Property cuts[] = {
        CutOut(kWidth, kHeight, 0, 0, kWidth + 1, 100),
        CutOut(kWidth, kHeight, 300, 0, 100, 100),
        CutOut(kWidth, kHeight, -1, 0, 100, 100),
        {"clap", Numbers({100, 0, 100, 0, 0, 0, 0, 0})},
        {"clap", Numbers({INT32_MAX, 1, INT32_MIN, 1, INT32_MIN, 1, INT32_MAX, 1})},
    };
    for (const Property& cut : cuts)
    {
        ExpectSame(Show({.items = {With(PlainPicture(), {cut})}}), Original());
    }
}

// Each of them applies to what the one before has left.
TEST(Heif, FollowsInstructionsInTheirOrder)
{
    for (const int quarters : {0, 1, 2, 3})
    {
        for (const bool leftForRight : {false, true})
        {
            SCOPED_TRACE(::testing::Message()
                         << quarters << " quarters, " << (leftForRight ? "left for right" : "up for down"));
            const Bitmap turned = Turned(Original(), quarters);
            const Property cutLater = CutOut(turned.width, turned.height, 30, 50, 120, 170);

            ExpectSame(Show({.items = {With(PlainPicture(), {TurnLeft(quarters), Mirror(leftForRight), cutLater})}}),
                       Part(Mirrored(turned, leftForRight), 30, 50, 120, 170));
            ExpectSame(Show({.items = {With(PlainPicture(), {Mirror(leftForRight), TurnLeft(quarters)})}}),
                       Turned(Mirrored(Original(), leftForRight), quarters));

            const Property cutFirst = CutOut(kWidth, kHeight, 30, 50, 200, 100);
            const Property cutAgain =
                CutOut(quarters % 2 == 0 ? 200 : 100, quarters % 2 == 0 ? 100 : 200, 10, 20, 80, 60);
            ExpectSame(
                Show({.items = {With(PlainPicture(), {cutFirst, TurnLeft(quarters), cutAgain, Mirror(leftForRight)})}}),
                Mirrored(Part(Turned(Part(Original(), 30, 50, 200, 100), quarters), 10, 20, 80, 60), leftForRight));
        }
    }
}

// --- Images that are made of others ----------------------------------------------------------------------------------

TEST(Heif, ShowsImagesInAnotherWay)
{
    const Description description{
        .items = {With(PlainPicture(), {CutOut(kWidth, kHeight, 20, 30, 240, 180), TurnLeft(1)}),
                  With(Derived("iden", {}, 180, 240), {TurnLeft(3), Mirror(true)})},
        .links = {{"dimg", 2, {1}}},
        .primary = 2,
    };
    ExpectSame(Show(description), Mirrored(Part(Original(), 20, 30, 240, 180), true));
}

TEST(Heif, LaysPicturesOnTopOfEachOther)
{
    constexpr int kSize = 400;
    for (const bool isLong : {false, true})
    {
        const size_t bytes = isLong ? 4 : 2;
        Bytes arrangement{0, static_cast<uint8_t>(isLong)};
        Append(arrangement, Numbers({0x2020, 0x4040, 0x8080, 0xffff}, 2)); // red, green, blue and opacity behind them
        Append(arrangement, Numbers({kSize, kSize, -100, -50, 150, 200}, bytes));
        const Description description{
            .items = {PlainPicture(), With(PlainPicture(), {TurnLeft(2)}), Derived("iovl", arrangement, kSize, kSize)},
            .links = {{"dimg", 3, {1, 2}}},
            .primary = 3,
        };
        const auto frame = Open(WriteHeif(description));
        WICPixelFormatGUID format{};
        ASSERT_HRESULT_SUCCEEDED(frame->GetPixelFormat(&format));
        EXPECT_EQ(format, GUID_WICPixelFormat32bppBGR);

        Bitmap expected{kSize, kSize, Bytes(size_t{4} * kSize * kSize)};
        const auto lay = [&](const Bitmap& picture, int left, int top) {
            for (int y = std::max(0, -top); y < picture.height && y + top < kSize; ++y)
            {
                for (int x = std::max(0, -left); x < picture.width && x + left < kSize; ++x)
                {
                    std::copy_n(picture.At(x, y), 4, expected.At(x + left, y + top));
                }
            }
        };
        lay(Rearranged(Bitmap{1, 1, {0x80, 0x40, 0x20, 0xff}}, kSize, kSize, [](int, int) { return std::pair(0, 0); }),
            0, 0);
        lay(Original(), -100, -50);
        lay(Turned(Original(), 2), 150, 200);
        ExpectSame(ReadPixels(frame.get()), expected);
    }
}

TEST(Heif, LetsTheBackgroundShineThrough)
{
    const Item opacity = TakeFrom("picture-alpha.heic", true);
    for (const int background : {0xffff, 0})
    {
        Bytes arrangement{0, 0};
        Append(arrangement, Numbers({0, 0, 0xffff, background, kWidth, kHeight, 0, 0}, 2));
        const Description description{
            .items = {PlainPicture(), opacity, Derived("iovl", arrangement, kWidth, kHeight)},
            .links = {{"auxl", 2, {1}}, {"dimg", 3, {1}}},
            .primary = 3,
        };
        const auto frame = Open(WriteHeif(description));
        WICPixelFormatGUID format{};
        ASSERT_HRESULT_SUCCEEDED(frame->GetPixelFormat(&format));
        EXPECT_EQ(format, background != 0 ? GUID_WICPixelFormat32bppBGR : GUID_WICPixelFormat32bppBGRA);

        // The opacity of the sample grows from the top to the bottom.
        const Bitmap actual = ReadPixels(frame.get());
        const Bitmap& original = Original();
        for (const int y : {30, 120, 210})
        {
            const double share = static_cast<double>(y) / (kHeight - 1);
            const uint8_t* pixel = actual.At(20, y);
            const uint8_t* source = original.At(20, y);
            if (background != 0)
            {
                EXPECT_NEAR(pixel[0], source[0] * share + 255 * (1 - share), 8) << y; // on blue
                EXPECT_NEAR(pixel[1], source[1] * share, 8) << y;
                EXPECT_NEAR(pixel[2], source[2] * share, 8) << y;
            }
            else
            {
                EXPECT_NEAR(pixel[1], source[1], 8) << y;
                EXPECT_NEAR(pixel[3], 255 * share, 6) << y;
            }
        }
    }
}

// Phones use whole pictures as tiles, but any image may be one.
TEST(Heif, AssemblesUnusualTiles)
{
    constexpr int kTileWidth = 160;
    Item grid = Derived("grid", {0, 0, 0, 1}, kWidth - 10, kHeight);
    Append(grid.data, Numbers({kWidth - 10, kHeight}, 2)); // a bit less than both of them
    const Description description{
        .items = {With(PlainPicture(), {CutOut(kWidth, kHeight, 0, 0, kTileWidth, kHeight)}),
                  With(PlainPicture(), {TurnLeft(1)}),
                  With(Derived("iden", {}, kTileWidth, kHeight),
                       {TurnLeft(3), CutOut(kWidth, kHeight, kTileWidth, 0, kTileWidth, kHeight)}),
                  grid},
        .links = {{"dimg", 3, {2}}, {"dimg", 4, {1, 3}}},
        .primary = 4,
    };
    ExpectSame(Show(description), Part(Original(), 0, 0, kWidth - 10, kHeight));
}

TEST(Heif, TreatsEveryTileLikeAnImage)
{
    constexpr int kHalf = kWidth / 2;
    Item grid = Derived("grid", {0, 0, 0, 1}, kWidth, kHeight);
    Append(grid.data, Numbers({kWidth, kHeight}, 2));
    const Item opacity = TakeFrom("picture-alpha.heic", true); // grows from the top to the bottom
    Description description{
        .items = {With(PlainPicture(), {CutOut(kWidth, kHeight, 0, 0, kHalf, kHeight)}),
                  With(PlainPicture(), {CutOut(kWidth, kHeight, kHalf, 0, kHalf, kHeight)}), grid, opacity},
        .links = {{"dimg", 3, {1, 2}}},
        .primary = 3,
    };
    ExpectSame(Show(description), Original());

    // One of them is transparent.
    description.links.push_back({"auxl", 4, {2}});
    const Bitmap actual = Show(description);
    EXPECT_EQ(actual.At(100, 60)[3], 255);
    EXPECT_NEAR(actual.At(kHalf + 100, 60)[3], 64, 6);
    EXPECT_GT(actual.At(kHalf + 100, kHeight - 1)[3], 249);
}

TEST(Heif, LeavesMissingTilesBlack)
{
    Item grid = Derived("grid", {0, 0, 0, 1}, 2 * kWidth, kHeight);
    Append(grid.data, Numbers({2 * kWidth, kHeight}, 2));
    Item damaged = PlainPicture();
    damaged.data.assign(40, 0);
    for (const Item& second : {damaged, Item{.type = "none"}})
    {
        const Bitmap actual = Show({
            .items = {PlainPicture(), second, grid},
            .links = {{"dimg", 3, {1, second.type == "none" ? size_t{9} : size_t{2}}}},
            .primary = 3,
        });
        ASSERT_EQ(actual.width, 2 * kWidth);
        ExpectSame(Part(actual, 0, 0, kWidth, kHeight), Original());
        EXPECT_LT(actual.At(kWidth + 100, 100)[0] + actual.At(kWidth + 100, 100)[1] + actual.At(kWidth + 100, 100)[2],
                  12);
    }
}

// A damaged file must not keep us busy for ever.
TEST(Heif, RefusesImagesThatAreMadeOfTooMany)
{
    Item grid = Derived("grid", {0, 0, 255, 255}, kWidth, kHeight);
    Append(grid.data, Numbers({kWidth, kHeight}, 2));
    Bytes arrangement{0, 0};
    Append(arrangement, Numbers({0, 0, 0, 0xffff, kWidth, kHeight}, 2));
    arrangement.resize(arrangement.size() + 4 * 60'000);
    const Item overlay = Derived("iovl", arrangement, kWidth, kHeight);
    const std::vector<size_t> many(60'000, 1);
    for (const Item& item : {grid, overlay, Derived("iden", {}, kWidth, kHeight)})
    {
        EXPECT_THROW(Show({.items = {item}, .links = {{"dimg", 1, many}}}), wil::ResultException) << item.type;
    }
    // This one does not go round in circles.
    EXPECT_THROW(Show({.items = {PlainPicture(), overlay}, .links = {{"dimg", 2, many}}, .primary = 2}),
                 wil::ResultException);
}

// --- How it is stored ------------------------------------------------------------------------------------------------

TEST(Heif, FindsTheDataEverywhere)
{
    for (int i = 0; i < 32; ++i)
    {
        Item picture = PlainPicture();
        picture.isInStructure = (i & 1) != 0;
        picture.pieces = (i & 2) != 0 ? 3 : 1;
        picture.isOpenEnded = (i & 4) != 0;
        const bool hasWideNumbers = (i & 8) != 0;
        const size_t count = hasWideNumbers ? 200 : 2; // more than fit into a short number
        const Description description{
            .items = {{.type = "Exif", .data = Bytes(99), .properties = std::vector<Property>(count, {"free", {}})},
                      picture},
            .primary = 2,
            .hasWideNumbers = hasWideNumbers,
            .hasLargeBox = (i & 16) != 0,
        };
        SCOPED_TRACE(i);
        ExpectSame(Show(description), Original());
    }
}

// Half of a photo is better than an error, for example when the disk was full or the connection was lost.
TEST(Heif, ShowsAsMuchAsThereIs)
{
    Bytes file = WriteHeif({.items = {PlainPicture()}});
    file.resize(file.size() - PlainPicture().data.size() / 2);
    const Bitmap actual = ReadPixels(Open(file).get());
    ASSERT_EQ(actual.width, kWidth);
    ASSERT_EQ(actual.height, kHeight);
    ExpectSame(Part(actual, 0, 0, kWidth, 60), Part(Original(), 0, 0, kWidth, 60));
}

TEST(Heif, IgnoresWhatFollowsThePicture)
{
    Item picture = PlainPicture();
    picture.data.insert(picture.data.end(), {0, 0, 0, 0, 'M', 'M', 0, 42});
    ExpectSame(Show({.items = {picture}}), Original());
}

// Metadata in the layout of TIFF, which says that the picture has to be turned.
Bytes MakeTiff(bool isLittleEndian)
{
    const auto number = [&](uint32_t value, size_t bytes) {
        Bytes data;
        Append(data, value, bytes);
        if (isLittleEndian)
        {
            std::ranges::reverse(data);
        }
        return data;
    };
    Bytes tiff;
    Append(tiff, isLittleEndian ? "II" : "MM");
    for (const Bytes& part :
         {number(42, 2), number(8, 4), number(2, 2),                                 // two entries
          number(0x010f, 2), number(2, 2), number(4, 4), Bytes{'A', 'b', 'c', 0},    // the maker
          number(0x0112, 2), number(3, 2), number(1, 4), number(6, 2), number(0, 2), // the orientation
          number(0, 4)})
    {
        Append(tiff, part);
    }
    return tiff;
}

// Not everybody who writes these files knows what belongs in front of the metadata.
TEST(Heif, FindsMetadataAndForgetsTheOrientation)
{
    for (const bool isLittleEndian : {true, false})
    {
        const Bytes tiff = MakeTiff(isLittleEndian);
        Bytes usual = Numbers({6});
        Append(usual, std::string_view("Exif\0\0", 6));
        for (const Bytes& prefix : {Numbers({0}), usual, Numbers({99}), Bytes{}})
        {
            Bytes data = prefix;
            Append(data, tiff);
            const auto frame = Open(WriteHeif({
                .items = {PlainPicture(), {.type = "Exif", .data = data}},
                .links = {{"cdsc", 2, {1}}},
            }));
            wil::com_ptr<IWICMetadataQueryReader> metadata;
            ASSERT_HRESULT_SUCCEEDED(frame->GetMetadataQueryReader(&metadata)) << prefix.size();
            wil::unique_prop_variant maker;
            ASSERT_HRESULT_SUCCEEDED(metadata->GetMetadataByName(L"/ifd/{ushort=271}", &maker));
            EXPECT_STREQ(maker.pszVal, "Abc");
            wil::unique_prop_variant orientation;
            ASSERT_HRESULT_SUCCEEDED(metadata->GetMetadataByName(L"/ifd/{ushort=274}", &orientation));
            EXPECT_EQ(orientation.uiVal, 1);
        }
    }
}

// --- Opacity and colours ---------------------------------------------------------------------------------------------

TEST(Heif, CutsAndStretchesTheOpacity)
{
    Item opacity = TakeFrom("picture-alpha.heic", true); // it grows from the top to the bottom
    const std::vector<Link> links{{"auxl", 2, {1}}};
    const Bitmap whole = Show({.items = {PlainPicture(), opacity}, .links = links});
    EXPECT_LT(whole.At(100, 0)[3], 6);
    EXPECT_NEAR(whole.At(100, 120)[3], 128, 6);
    EXPECT_GT(whole.At(100, kHeight - 1)[3], 249);

    // What is done with the picture is also done with its opacity.
    const Item lowerHalf = With(PlainPicture(), {CutOut(kWidth, kHeight, 0, 120, kWidth, 120), TurnLeft(1)});
    const Bitmap turned = Show({.items = {lowerHalf, opacity}, .links = links});
    ASSERT_EQ(turned.width, 120);
    ASSERT_EQ(turned.height, kWidth);
    EXPECT_NEAR(turned.At(0, 100)[3], 128, 6);
    EXPECT_GT(turned.At(119, 100)[3], 249);

    // If it is smaller than the picture, it has less detail. Here only the upper left quarter of it is meant.
    std::ranges::find(opacity.properties, "ispe", &Property::name)->content = SizeOf(kWidth / 2, kHeight / 2).content;
    const Bitmap stretched = Show({.items = {PlainPicture(), opacity}, .links = links});
    EXPECT_LT(stretched.At(100, 0)[3], 6);
    EXPECT_NEAR(stretched.At(100, 120)[3], 64, 6);
    EXPECT_NEAR(stretched.At(100, kHeight - 1)[3], 127, 6);
}

// The darkest value means nothing and the brightest everything, whatever the codec says about brightness.
TEST(Heif, TakesTheOpacityLiterally)
{
    const Film film("hevc-grey.mp4"); // from 16 to 235
    const Item grey{
        .type = "hvc1", .data = film.pictures.at(0), .properties = {{"hvcC", film.configuration}, SizeOf(320, 180)}};
    const Item sample = TakeFrom("picture-alpha.heic", true);
    const Property isOpacity = *std::ranges::find(sample.properties, "auxC", &Property::name);
    const Bitmap brightness = Show({.items = {With(grey, {Colors(2, 2, 2, true)})}});
    const Bitmap actual = Show({.items = {grey, With(grey, {isOpacity})}, .links = {{"auxl", 2, {1}}}});
    for (size_t i = 0; i < actual.pixels.size(); i += 4)
    {
        ASSERT_NEAR(actual.pixels[i + 3], brightness.pixels[i], 3) << "pixel " << i / 4;
    }
}

TEST(Heif, ShowsPicturesWithoutTheirDamagedOpacity)
{
    Item opacity = TakeFrom("picture-alpha.heic", true);
    opacity.data.assign(opacity.data.size(), 0xff);
    ExpectSame(Show({.items = {PlainPicture(), opacity}, .links = {{"auxl", 2, {1}}}}), Original());
}

TEST(Heif, DividesColorsByTheOpacity)
{
    const Item opacity = TakeFrom("picture-alpha.heic", true);
    const Bitmap plain = Show({.items = {PlainPicture(), opacity}, .links = {{"auxl", 2, {1}}}});
    const Bitmap divided = Show({.items = {PlainPicture(), opacity}, .links = {{"auxl", 2, {1}}, {"prem", 1, {2}}}});
    for (const int y : {60, 120, 200, 239})
    {
        const uint8_t* before = plain.At(20, y);
        const uint8_t* after = divided.At(20, y);
        ASSERT_EQ(after[3], before[3]);
        for (int i = 0; i < 3; ++i)
        {
            EXPECT_NEAR(after[i], std::min(255.0, before[i] * 255.0 / before[3]), 1) << "row " << y;
        }
    }
}

// Tools that change a photo also change what the file says about it, but not what is in the picture.
TEST(Heif, BelievesTheFileMoreThanThePicture)
{
    const Item picture = WithoutColors(PlainPicture());
    ExpectSame(Show({.items = {With(picture, {Colors(1, 13, 6, true)})}}), Original());

    // The same data with the matrix for HD. This is what the red area of the picture has to look like then.
    const double red = 208;
    const double green = 32;
    const double blue = 32;
    const double brightness = 0.299 * red + 0.587 * green + 0.114 * blue;
    const Bitmap hd = Show({.items = {With(picture, {Colors(1, 13, 1, true)})}});
    const uint8_t* pixel = hd.At(kWidth / 8 + 20, kHeight / 8 + 20);
    EXPECT_NEAR(pixel[2], brightness + (red - brightness) / 1.402 * 1.5748, 5);
    EXPECT_NEAR(pixel[0], brightness + (blue - brightness) / 1.772 * 1.8556, 5);

    // And if the darkest value is 16 and the brightest 235.
    const Bitmap limited = Show({.items = {With(picture, {Colors(1, 13, 6, false)})}});
    const uint8_t* other = limited.At(kWidth * 5 / 8, kHeight * 11 / 16); // in the green area
    EXPECT_NEAR(other[1], std::min(255.0, (192 - 16) * 255 / 219.0), 12);
}

// Not everything that is said about colours means something, but there is always a picture.
TEST(Heif, ShowsPicturesInStrangeColors)
{
    const Item picture = WithoutColors(PlainPicture());
    const Bitmap usual = Show({.items = {With(picture, {Colors(1, 13, 9, true)})}});
    ExpectSame(Show({.items = {With(picture, {Colors(1, 13, 10, true)})}}), usual, 60); // hardly a difference
    for (const auto& [primaries, transfer, matrix] :
         {std::array{1, 13, 8}, std::array{9, 16, 14}, std::array{9, 200, 9}, std::array{12, 13, 200},
          std::array{0xffff, 0xffff, 0xffff}, std::array{9, 18, 0}, std::array{11, 0, 3}})
    {
        const Bitmap actual = Show({.items = {With(picture, {Colors(primaries, transfer, matrix, true)})}});
        EXPECT_EQ(actual.width, kWidth) << primaries << ", " << transfer << ", " << matrix;
    }
}

// Without colours, 16 is black and 235 white too, unless something else is said.
TEST(Heif, ShowsGreyAsItIs)
{
    const Film film("hevc-grey.mp4");
    const Item picture{
        .type = "hvc1",
        .data = film.pictures.at(0),
        .properties = {{"hvcC", film.configuration}, SizeOf(320, 180)},
    };
    const auto brightnessOf = [](const Bitmap& bitmap) {
        std::vector<int> values;
        for (size_t i = 0; i < bitmap.pixels.size(); i += 4)
        {
            EXPECT_EQ(bitmap.pixels[i], bitmap.pixels[i + 2]) << "it has a colour";
            values.push_back(bitmap.pixels[i]);
        }
        std::ranges::sort(values);
        return std::pair(values[values.size() / 100], values[values.size() * 99 / 100]);
    };
    const auto [darkest, brightest] = brightnessOf(Show({.items = {picture}}));
    const auto [darkestFull, brightestFull] = brightnessOf(Show({.items = {With(picture, {Colors(2, 2, 2, true)})}}));
    EXPECT_NEAR(darkest, std::max(0.0, (darkestFull - 16) * 255 / 219.0), 2);
    EXPECT_NEAR(brightest, std::min(255.0, (brightestFull - 16) * 255 / 219.0), 2);
    EXPECT_LT(darkest, darkestFull);
}

// --- Several pictures in one -----------------------------------------------------------------------------------------

// Reads and writes AV1 by the bit.
class Bits
{
public:
    explicit Bits(Bytes data = {}) : m_data(std::move(data)), m_size(m_data.size() * 8) {}

    size_t Left() const { return m_size - m_position; }
    uint32_t Read(size_t count)
    {
        uint32_t value = 0;
        for (; count > 0; --count, ++m_position)
        {
            value = value << 1 | (m_data[m_position / 8] >> (7 - m_position % 8) & 1);
        }
        return value;
    }
    void Write(uint32_t value, size_t count)
    {
        for (; count > 0; --count, ++m_size)
        {
            m_data.resize(m_size / 8 + 1);
            m_data[m_size / 8] |= static_cast<uint8_t>((value >> (count - 1) & 1) << (7 - m_size % 8));
        }
    }
    const Bytes& Data() const { return m_data; }

private:
    Bytes m_data;
    size_t m_size = 0;
    size_t m_position = 0;
};

struct Av1Unit
{
    int type = 0;
    Bytes data;
};

std::vector<Av1Unit> SplitAv1(std::span<const uint8_t> data)
{
    std::vector<Av1Unit> units;
    while (!data.empty())
    {
        const int type = data[0] >> 3 & 15;
        size_t size = 0;
        size_t header = 1;
        for (size_t shift = 0;; shift += 7)
        {
            const uint8_t byte = data[header++];
            size |= size_t{byte & 0x7fu} << shift;
            if (byte < 0x80)
            {
                break;
            }
        }
        units.push_back({type, Bytes(data.begin() + static_cast<ptrdiff_t>(header),
                                     data.begin() + static_cast<ptrdiff_t>(header + size))});
        data = data.subspan(header + size);
    }
    return units;
}

void AppendAv1(Bytes& data, const Av1Unit& unit, int layer = -1)
{
    data.push_back(static_cast<uint8_t>(unit.type << 3 | (layer >= 0 ? 4 : 0) | 2));
    if (layer >= 0)
    {
        data.push_back(static_cast<uint8_t>(layer << 3));
    }
    size_t size = unit.data.size();
    for (; size >= 0x80; size >>= 7)
    {
        data.push_back(static_cast<uint8_t>(size | 0x80));
    }
    data.push_back(static_cast<uint8_t>(size));
    Append(data, unit.data);
}

constexpr int kSequenceHeader = 1;
constexpr int kFrame = 6;

// Says that there are two layers, and that one can be decoded without the other.
Av1Unit WithTwoLayers(const Av1Unit& header)
{
    Bits source(header.data);
    Bits target;
    target.Write(source.Read(3), 3); // profile
    EXPECT_EQ(source.Read(2), 0u) << "the header is a short one for a single picture";
    EXPECT_EQ(source.Read(2), 0u) << "there are times in the header";
    target.Write(0, 4);
    EXPECT_EQ(source.Read(5), 0u) << "there are several layers already";
    EXPECT_EQ(source.Read(12), 0u);
    const uint32_t level = source.Read(5);
    EXPECT_LE(level, 7u);
    target.Write(1, 5); // one more than one version
    for (const uint32_t layers : {0x301u, 0x101u})
    {
        target.Write(layers, 12);
        target.Write(level, 5);
    }
    while (source.Left() > 0)
    {
        target.Write(source.Read(1), 1);
    }
    return {kSequenceHeader, target.Data()};
}

TEST(Heif, ChoosesALayer)
{
    // Two pictures that do not need others: the first, and the one after half of the film.
    const Film film("av1-main.mp4");
    const std::vector<Av1Unit> first = SplitAv1(film.pictures.at(0));
    const std::vector<Av1Unit> second = SplitAv1(film.pictures.at(15));
    const auto find = [](const std::vector<Av1Unit>& units, int type) {
        const auto found = std::ranges::find(units, type, &Av1Unit::type);
        THROW_HR_IF(E_UNEXPECTED, found == units.end());
        return *found;
    };
    const Av1Unit header = find(first, kSequenceHeader);
    const auto picture = [&](const Bytes& data, std::initializer_list<Property> properties) {
        return Show({.items = {With({.type = "av01", .data = data, .properties = {SizeOf(320, 180)}}, properties)}});
    };
    const auto alone = [&](const std::vector<Av1Unit>& units) {
        Bytes data;
        AppendAv1(data, header);
        AppendAv1(data, find(units, kFrame));
        return picture(data, {});
    };
    const Bitmap base = alone(first);
    const Bitmap best = alone(second);
    ASSERT_LT(Psnr(base.pixels, best.pixels), 40) << "the pictures are too similar";

    Bytes data;
    AppendAv1(data, WithTwoLayers(header));
    AppendAv1(data, find(first, kFrame), 0);
    AppendAv1(data, find(second, kFrame), 1);
    const Property baseOnly{"a1op", {1}};
    EXPECT_EQ(picture(data, {}).pixels, best.pixels);
    EXPECT_EQ(picture(data, {baseOnly}).pixels, base.pixels);
    EXPECT_EQ(picture(data, {{"lsel", {0, 0}}}).pixels, base.pixels);
    EXPECT_EQ(picture(data, {{"lsel", {0, 1}}}).pixels, best.pixels);
    EXPECT_EQ(picture(data, {{"lsel", {0xff, 0xff}}}).pixels, best.pixels);
}

// The second picture of a film needs the first one.
TEST(Heif, DecodesPicturesThatNeedOthers)
{
    const Film film("hevc-main.mp4");
    const auto item = [&](size_t index) {
        return Item{.type = "hvc1",
                    .data = film.pictures.at(index),
                    .properties = {{"hvcC", film.configuration}, SizeOf(320, 180)}};
    };
    const Bitmap first = Show({.items = {item(0)}});
    const Bitmap second = Show({.items = {item(0), item(1)}, .links = {{"pred", 2, {1}}}, .primary = 2});
    EXPECT_GT(Psnr(first.pixels, second.pixels), 15) << "it is not the same film";
    EXPECT_LT(Psnr(first.pixels, second.pixels), 45) << "it is the first picture";
}

TEST(Heif, ShowsTheFirstPictureOfAFilm)
{
    Film film("hevc-main.mp4");
    const Item first{
        .type = "hvc1", .data = film.pictures.at(0), .properties = {{"hvcC", film.configuration}, SizeOf(320, 180)}};
    std::ranges::copy(std::string_view("hevc"), film.data.begin() + 8); // the kind of file
    Append(film.data, Box("free", Bytes(200'000)));                     // too long to be read at once
    ExpectSame(ReadPixels(Open(film.data).get()), Show({.items = {first}}), 28);

    // Now it begins later, but the pictures before are still needed to decode the others.
    const auto list = std::ranges::search(film.data, std::string_view("elst")).begin();
    ASSERT_NE(list, film.data.end());
    const auto start = list + 16; // after the version, the number of entries and the duration
    ASSERT_EQ(start[0] << 8 | start[1], 0);
    const int time = start[2] << 8 | start[3];
    start[2] = static_cast<uint8_t>((time + 100) >> 8);
    start[3] = static_cast<uint8_t>(time + 100);
    const Bitmap later = ReadPixels(Open(film.data).get());
    const Bitmap second = Show({
        .items = {first, {.type = "hvc1", .data = film.pictures.at(1), .properties = first.properties}},
        .links = {{"pred", 2, {1}}},
        .primary = 2,
    });
    ExpectSame(later, second, 28);
}

// --- Thumbnails ------------------------------------------------------------------------------------------------------

TEST(Heif, UsesTheSmallVersionForThumbnails)
{
    // Four times the picture, and a small version with other colours, to tell the difference.
    Item photo = Derived("grid", {0, 0, 1, 1}, 2 * kWidth, 2 * kHeight);
    Append(photo.data, Numbers({2 * kWidth, 2 * kHeight}, 2));
    const Item preview = With(WithoutColors(PlainPicture()), {Colors(1, 13, 1, true)});
    Item damaged = preview;
    damaged.data.assign(damaged.data.size(), 0xff);

    struct Case
    {
        const char* name;
        Item preview;
        UINT size;
        bool isUsed;
    };
    const Case cases[] = {
        {"large enough", preview, 96, true},
        {"just large enough", preview, 213, true},
        {"too small", preview, 256, false},
        {"turned", With(preview, {TurnLeft(2)}), 96, false},
        {"cut", With(preview, {CutOut(kWidth, kHeight, 0, 20, kWidth, 200)}), 96, false},
        {"damaged", damaged, 96, false},
    };
    for (const Case& test : cases)
    {
        SCOPED_TRACE(test.name);
        Description description{
            .items = {PlainPicture(), photo, test.preview},
            .links = {{"dimg", 2, {1, 1, 1, 1}}, {"thmb", 3, {2}}},
            .primary = 2,
        };
        const Bitmap actual = MakeThumbnail(WriteHeif(description), test.size);
        description.links.pop_back();
        const Bitmap fromPhoto = MakeThumbnail(WriteHeif(description), test.size);
        const Bitmap fromPreview = MakeThumbnail(WriteHeif({.items = {preview}}), test.size);
        ASSERT_LT(Psnr(fromPhoto.pixels, fromPreview.pixels), 30) << "there is no difference";
        EXPECT_EQ(actual.width, fromPhoto.width);
        EXPECT_EQ(actual.pixels, test.isUsed ? fromPreview.pixels : fromPhoto.pixels);
    }

    // It has no opacity here, so it is not the same picture.
    const Bitmap transparent =
        MakeThumbnail(WriteHeif({
                          .items = {PlainPicture(), TakeFrom("picture-alpha.heic", true), preview},
                          .links = {{"auxl", 2, {1}}, {"thmb", 3, {1}}},
                      }),
                      96);
    EXPECT_LT(transparent.At(40, 0)[3], 16);
}

// Explorer does not know what a profile is. With this one, red and blue have changed places.
TEST(Heif, ConvertsThumbnailsToTheColorsOfTheScreen)
{
    const Item grid = TakeFrom("picture-grid.heic");
    Property profile = *std::ranges::find(grid.properties, "colr", &Property::name);
    const auto find = [&](std::string_view name) {
        const auto found = std::ranges::search(profile.content, name);
        THROW_HR_IF(E_UNEXPECTED, found.empty());
        return found.begin();
    };
    std::iter_swap(find("rXYZ"), find("bXYZ"));

    const Bitmap& original = Original();
    const Bitmap expected = [&] {
        Bitmap bitmap = original;
        for (size_t i = 0; i < bitmap.pixels.size(); i += 4)
        {
            std::swap(bitmap.pixels[i], bitmap.pixels[i + 2]);
        }
        return bitmap;
    }();
    const Bytes file = WriteHeif({.items = {With(PlainPicture(), {profile})}});
    ExpectSame(MakeThumbnail(file, kWidth), expected, 28);
    // Programs get the profile, and the colours as they are.
    ExpectSame(ReadPixels(Open(file).get()), original);
}

// --- Damage ----------------------------------------------------------------------------------------------------------

TEST(Heif, SurvivesDamage)
{
    Item grid = Derived("grid", {0, 0, 0, 1}, 2 * kWidth, kHeight);
    Append(grid.data, Numbers({2 * kWidth, kHeight}, 2));
    Bytes arrangement{0, 0};
    Append(arrangement, Numbers({0, 0, 0xffff, 0x8000, 200, 200, -30, 20}, 2));
    const Description description{
        .items = {With(PlainPicture(), {CutOut(kWidth, kHeight, 10, 20, 200, 100), TurnLeft(1), Mirror(true)}),
                  TakeFrom("picture-alpha.heic", true), PlainPicture(), grid,
                  With(Derived("iden", {}, kWidth, kHeight), {TurnLeft(2)}), Derived("iovl", arrangement, 200, 200)},
        .links = {{"auxl", 2, {1}}, {"dimg", 4, {3, 3}}, {"dimg", 5, {4}}, {"dimg", 6, {5}}, {"thmb", 1, {6}}},
        .primary = 6,
    };
    const Bytes original = WriteHeif(description);
    const size_t structureSize = original.size() - PlainPicture().data.size() * 2; // everything interesting is in there
    std::mt19937 random(2026);
    for (int i = 0; i < 150; ++i)
    {
        Bytes data = original;
        for (int k = 0; k < 1 + i % 3; ++k)
        {
            data[random() % structureSize] = static_cast<uint8_t>(random());
        }
        try
        {
            const auto frame = Open(data);
            uint8_t pixel[4];
            const WICRect corner{0, 0, 1, 1};
            frame->CopyPixels(&corner, sizeof(pixel), sizeof(pixel), pixel); // may fail, must not crash
            MakeThumbnail(data, 64);
        }
        catch (const wil::ResultException&)
        {
            continue;
        }
    }
}

} // namespace
} // namespace lctest
