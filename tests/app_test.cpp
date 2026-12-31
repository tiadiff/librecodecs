// The icons of apps, and of what belongs to games. The tests write the files themselves, and all pictures in them have
// one colour.

#include "pch.h"

#include "image/previews.h"
#include "support/made_files.h"

#include <gtest/gtest.h>
#include <zlib.h>

#include <format>
#include <functional>

namespace lctest
{
namespace
{

using namespace std::string_literals;

constexpr uint32_t kRed = 0xff0000;
constexpr uint32_t kGreen = 0x00ff00;
constexpr uint32_t kBlue = 0x0000ff;
constexpr uint32_t kOpaque = 0xff000000;

lc::Picture Show(const std::string& file, int size = 0)
{
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()));
    THROW_HR_IF_NULL(E_FAIL, reader);
    return reader->Decode(size);
}

// Written like 0xaarrggbb. 0 if nothing is there.
uint32_t ColorAt(const lc::Picture& picture, int x, int y)
{
    uint32_t color = 0;
    memcpy(&color, &picture.pixels[size_t{4} * (size_t{1} * y * picture.width + x)], sizeof(color));
    return color >> 24 == 0 ? 0 : color;
}

// Of a picture that only has one
uint32_t ColorOf(const std::string& file)
{
    try
    {
        const lc::Picture picture = Show(file);
        return ColorAt(picture, picture.width / 2, picture.height / 2) & 0xffffff;
    }
    catch (const wil::ResultException&)
    {
        return 0;
    }
}

// --- Apps for phones ------------------------------------------------------------------------------------------------

struct Value
{
    uint8_t kind = 0;
    uint32_t data = 0;
    std::string text;
};

Value Text(const std::string& text)
{
    return {.kind = 3, .text = text};
}

Value Reference(uint32_t number)
{
    return {.kind = 1, .data = number};
}

Value Color(uint32_t color)
{
    return {.kind = 0x1c, .data = color};
}

Value Number(float number)
{
    return {.kind = 4, .data = std::bit_cast<uint32_t>(number)};
}

struct Element
{
    std::string name;
    std::vector<std::pair<std::string, Value>> attributes;
    std::vector<Element> items;
};

std::string Chunk(uint16_t kind, const std::string& header, const std::string& content)
{
    const auto length = static_cast<uint16_t>(8 + header.size());
    return Bytes(kind) + Bytes(length) + Bytes(static_cast<uint32_t>(length + content.size())) + header + content;
}

// All texts of a file are together, and the others only have their numbers.
class Texts
{
public:
    explicit Texts(bool isUtf8) : m_isUtf8(isUtf8) {}

    uint32_t NumberOf(const std::string& text)
    {
        const auto found = std::ranges::find(m_texts, text);
        const auto number = static_cast<uint32_t>(found - m_texts.begin());
        if (found == m_texts.end())
        {
            m_texts.push_back(text);
        }
        return number;
    }

    // What the value is, behind its size
    std::string Write(const Value& value)
    {
        const uint32_t data = value.kind == 3 ? NumberOf(value.text) : value.data;
        return Bytes(uint16_t{8}) + '\0' + static_cast<char>(value.kind) + Bytes(data);
    }

    std::string Finish() const
    {
        std::string places;
        std::string letters;
        for (const std::string& text : m_texts)
        {
            places += Bytes(static_cast<uint32_t>(letters.size()));
            const auto length = static_cast<uint16_t>(text.size());
            letters += m_isUtf8 ? std::string(2, static_cast<char>(length)) : Bytes(length);
            for (const char letter : text)
            {
                letters += m_isUtf8 ? std::string(1, letter) : Bytes(static_cast<uint16_t>(letter));
            }
            letters += "\0\0"s;
        }
        const auto count = static_cast<uint32_t>(m_texts.size());
        letters.resize((letters.size() + 3) / 4 * 4);
        return Chunk(1, Bytes(count) + Bytes(0u) + Bytes(m_isUtf8 ? 0x100u : 0u) + Bytes(28 + 4 * count) + Bytes(0u),
                     places + letters);
    }

private:
    bool m_isUtf8;
    std::vector<std::string> m_texts;
};

std::string MakeXml(const Element& root, bool isUtf8 = false)
{
    Texts texts(isUtf8);
    std::string elements;
    const std::string place = Bytes(1u) + Bytes(UINT32_MAX); // in the text that this has been, and a remark
    const std::function<void(const Element&)> write = [&](const Element& element) {
        const std::string name = Bytes(UINT32_MAX) + Bytes(texts.NumberOf(element.name));
        std::string attributes;
        for (const auto& [attribute, value] : element.attributes)
        {
            const uint32_t raw = value.kind == 3 ? texts.NumberOf(value.text) : UINT32_MAX;
            attributes += Bytes(UINT32_MAX) + Bytes(texts.NumberOf(attribute)) + Bytes(raw) + texts.Write(value);
        }
        elements +=
            Chunk(0x102, place,
                  name + Bytes(uint16_t{20}) + Bytes(uint16_t{20}) +
                      Bytes(static_cast<uint16_t>(element.attributes.size())) + std::string(6, '\0') + attributes);
        std::ranges::for_each(element.items, write);
        elements += Chunk(0x103, place, name);
    };
    write(root);
    return Chunk(3, "", texts.Finish() + elements);
}

struct Choice
{
    uint32_t number = 0;
    uint16_t density = 0;
    Value value;
};

enum class Layout
{
    Usual,
    Sparse, // only lists what is there
    Short,  // with places of 16 bits
    Compact // without a size in front of every value
};

std::string MakeTable(const std::vector<Choice>& choices, bool isUtf8 = true, Layout layout = Layout::Usual)
{
    Texts texts(isUtf8);
    std::string types;
    for (const auto& [number, density, value] : choices)
    {
        const auto index = static_cast<uint16_t>(number);
        const uint32_t count = layout == Layout::Sparse ? 1 : index + 1;
        std::string places;
        for (uint32_t i = 0; i < count; ++i)
        {
            const bool isIt = i + 1 == count;
            places += layout == Layout::Sparse  ? Bytes(uint32_t{index})
                      : layout == Layout::Short ? Bytes(static_cast<uint16_t>(isIt ? 0 : 0xffff))
                                                : Bytes(isIt ? 0u : UINT32_MAX);
        }
        places.resize((places.size() + 3) / 4 * 4);
        const uint32_t data = value.kind == 3 ? texts.NumberOf(value.text) : value.data;
        const std::string entry =
            layout == Layout::Compact
                ? Bytes(uint16_t{0}) + Bytes(static_cast<uint16_t>(value.kind << 8 | 8)) + Bytes(data)
                : Bytes(uint16_t{8}) + Bytes(uint16_t{0}) + Bytes(0u) + texts.Write(value);
        std::string screen = Bytes(28u) + std::string(10, '\0') + Bytes(density);
        screen.resize(28);
        const auto flags = static_cast<char>(layout == Layout::Sparse ? 1 : layout == Layout::Short ? 2 : 0);
        const auto begin = static_cast<uint32_t>(20 + screen.size() + places.size());
        types += Chunk(0x201,
                       std::string(1, static_cast<char>(number >> 16)) + flags + "\0\0"s + Bytes(count) + Bytes(begin) +
                           screen,
                       places + entry);
    }
    const std::string package = Chunk(0x200, Bytes(0x7fu) + std::string(256 + 20, '\0'), types);
    return Chunk(2, Bytes(1u), texts.Finish() + package);
}

constexpr uint32_t kIcon = 0x7f010003;
constexpr uint32_t kBackground = 0x7f020000;
constexpr uint32_t kDrawing = 0x7f030001;
constexpr uint32_t kGradient = 0x7f040000;

std::string MakeManifest(const Value& icon, bool isUtf8 = false)
{
    return MakeXml({"manifest", {{"package", Text("an.app")}}, {{"application", {{"icon", icon}}}}}, isUtf8);
}

TEST(App, HasOneIconForEveryScreen)
{
    // With 100 pixels, it is large enough.
    const std::vector<uint32_t> fine(100, kGreen);
    for (const Layout layout : {Layout::Usual, Layout::Sparse, Layout::Short, Layout::Compact})
    {
        for (const bool isUtf8 : {false, true})
        {
            const std::string table = MakeTable(
                {{kIcon, 160, Text("res/a.png")}, {kIcon, 640, Text("res/b.png")}, {kIcon, 320, Text("res/c.png")}},
                isUtf8, layout);
            const std::string app = MakeArchive({{"AndroidManifest.xml", MakeManifest(Reference(kIcon), isUtf8)},
                                                 {"resources.arsc", table},
                                                 {"res/a.png", MakePng(kRed)},
                                                 {"res/b.png", MakePng(fine)},
                                                 {"res/c.png", MakePng(kBlue)}});
            EXPECT_EQ(ColorOf(app), kGreen) << static_cast<int>(layout) << isUtf8;
        }
    }
}

// The icons of newer apps consist of a background and something in front of it, which is a drawing in most cases.
std::string MakeAppWithLayers()
{
    const Element icon = {
        "adaptive-icon",
        {},
        {{"background", {{"drawable", Reference(kBackground)}}}, {"foreground", {{"drawable", Reference(kDrawing)}}}}};
    const Element square = {"path", {{"pathData", Text("M44,44h20v20h-20z")}, {"fillColor", Color(kOpaque | kRed)}}};
    const Element larger = {
        "group",
        {{"pivotX", Number(54)}, {"pivotY", Number(54)}, {"scaleX", Number(2)}, {"scaleY", Number(2)}},
        {square}};
    const Element bar = {"path", {{"pathData", Text("M0,80h108v10h-108z")}, {"fillColor", Reference(kGradient)}}};
    const Element drawing = {
        "vector", {{"viewportWidth", Number(108)}, {"viewportHeight", Number(108)}}, {larger, bar}};
    const Element gradient = {"gradient",
                              {{"startX", Number(18)},
                               {"endX", Number(90)},
                               {"startColor", Color(kOpaque | kRed)},
                               {"endColor", Color(kOpaque | kGreen)}}};
    return MakeArchive({{"AndroidManifest.xml", MakeManifest(Reference(kIcon))},
                        {"resources.arsc", MakeTable({{kIcon, 160, Text("res/small.png")},
                                                      {kIcon, 0xfffe, Text("res/icon.xml")},
                                                      {kBackground, 0, Color(kOpaque | kBlue)},
                                                      {kDrawing, 0, Text("res/drawing.xml")},
                                                      {kGradient, 0, Text("res/gradient.xml")}})},
                        {"res/small.png", MakePng(kGreen)},
                        {"res/icon.xml", MakeXml(icon)},
                        {"res/drawing.xml", MakeXml(drawing)},
                        {"res/gradient.xml", MakeXml(gradient, true)}});
}

TEST(App, HasAnIconOfSeveralLayers)
{
    const std::string app = MakeAppWithLayers();
    const lc::Picture picture = Show(app);
    ASSERT_EQ(picture.width, 512);
    ASSERT_EQ(picture.height, 512);
    // Phones only show 72 of the 108 points, and round the corners.
    const auto at = [&](int x, int y) { return ColorAt(picture, (x - 18) * 512 / 72, (y - 18) * 512 / 72); };
    EXPECT_EQ(at(54, 54), kOpaque | kRed);
    EXPECT_EQ(at(36, 36), kOpaque | kRed);
    EXPECT_EQ(at(30, 54), kOpaque | kBlue);
    EXPECT_EQ(at(54, 30), kOpaque | kBlue);
    EXPECT_EQ(at(18, 18), 0u);
    const uint32_t left = at(36, 85);
    const uint32_t right = at(72, 85);
    EXPECT_GT(left >> 16 & 255, left >> 8 & 255) << "from red";
    EXPECT_LT(right >> 16 & 255, right >> 8 & 255) << "to green";

    // Some stores put several of them into one file, and some of these have an icon of their own.
    EXPECT_EQ(ColorOf(MakeArchive({{"config.arm64_v8a.apk", "libraries"}, {"base.apk", app}})), kRed);
    EXPECT_EQ(ColorOf(MakeArchive({{"icon.png", MakePng(kGreen)}, {"base.apk", app}})), kGreen);
}

TEST(App, MayBeDamaged)
{
    // Whatever happens, it has to end.
    const std::string app = MakeAppWithLayers();
    for (size_t i = 0; i < app.size(); i += 61)
    {
        std::string damaged = app;
        damaged[i] = static_cast<char>(~damaged[i]);
        ColorOf(damaged);
        ColorOf(app.substr(0, i));
    }
    // It leads to itself.
    EXPECT_EQ(ColorOf(MakeArchive({{"AndroidManifest.xml", MakeManifest(Reference(kIcon))},
                                   {"resources.arsc", MakeTable({{kIcon, 0, Reference(kIcon)}})}})),
              0u);
}

TEST(App, ForBrowsersSaysWhereItsIconIs)
{
    const std::vector<ArchivedFile> files = {
        {"manifest.json", R"({"name": "one", "icons": {"16": "small.png", "128": "/pictures/large.png"}})"},
        {"small.png", MakePng(kBlue)},
        {"pictures/large.png", MakePng(kRed)}};
    const std::string archive = MakeArchive(files);
    EXPECT_EQ(ColorOf(archive), kRed);
    // Chrome puts signatures in front of it.
    EXPECT_EQ(ColorOf("Cr24" + Bytes(3u) + Bytes(9u) + "signature" + archive), kRed);
    EXPECT_EQ(ColorOf("Cr24" + Bytes(2u) + Bytes(3u) + Bytes(9u) + "keysignature" + archive), kRed);
    EXPECT_EQ(ColorOf("Cr24" + Bytes(3u) + Bytes(1'000'000'000u) + archive), 0u);
    EXPECT_EQ(
        ColorOf(MakeArchive({{"manifest.json", R"({"action": {"default_icon": "a.png"}})"}, {"a.png", MakePng(kRed)}})),
        kRed);
    EXPECT_EQ(ColorOf(MakeArchive({{"extension.vsixmanifest", "text"},
                                   {"extension/package.json", R"({"icon": "./images/a.png"})"},
                                   {"extension/images/b.png", MakePng(kBlue)},
                                   {"extension/images/a.png", MakePng(kRed)}})),
              kRed)
        << "Visual Studio Code";
}

// --- Computers of Apple, and the Nintendo DS ------------------------------------------------------------------------

std::string MakeMacIcon(const std::vector<ArchivedFile>& parts)
{
    std::string content;
    for (const auto& [name, data] : parts)
    {
        content += name + Bytes(_byteswap_ulong(static_cast<uint32_t>(8 + data.size()))) + data;
    }
    return "icns" + Bytes(_byteswap_ulong(static_cast<uint32_t>(8 + content.size()))) + content;
}

// In the way of the tools of Apple: red and blue are exchanged, the colours are multiplied with the opacity, and the
// packed pixels have no beginning.
std::string MakeApplePng(int side, uint32_t color)
{
    std::string file = "\x89PNG\r\n\x1a\n";
    const auto add = [&](const std::string& content) {
        const auto length = static_cast<uint32_t>(content.size() - 4);
        file += Bytes(_byteswap_ulong(length)) + content + "sum "; // which nobody looks at
    };
    std::string pixels;
    for (int row = 0; row < side; ++row)
    {
        pixels += '\0';
        for (int column = 0; column < side; ++column)
        {
            const uint32_t opacity = color >> 24;
            for (const int shift : {0, 8, 16})
            {
                pixels += static_cast<char>((color >> shift & 255) * opacity / 255);
            }
            pixels += static_cast<char>(opacity);
        }
    }
    add("CgBI\x50\0\x20\6"s);
    add("IHDR" + Bytes(_byteswap_ulong(side)) + Bytes(_byteswap_ulong(side)) + "\x08\x06\0\0\0"s);
    add("IDAT" + Pack(pixels, -MAX_WBITS));
    add("IEND");
    return file;
}

TEST(App, ForAnIphoneHasARoundIcon)
{
    const auto show = [](const std::string& icon) {
        return Show(MakeArchive({{"Payload/Some App.app/AppIcon60x60@2x.png", MakeApplePng(8, kOpaque | kBlue)},
                                 {"Payload/Some App.app/Appicon76x76@2x~ipad.png", icon},
                                 {"Payload/Some App.app/background.png", std::string(5000, 'x')},
                                 {"Payload/Some App.app/PlugIns/Other.appex/AppIcon.png", std::string(5000, 'x')}}));
    };
    const lc::Picture icon = show(MakeApplePng(64, kOpaque | kRed));
    ASSERT_EQ(icon.width, 64) << "the largest one";
    EXPECT_EQ(ColorAt(icon, 32, 32), kOpaque | kRed);
    EXPECT_EQ(ColorAt(icon, 1, 1), 0u) << "Its corners are cut off.";
    EXPECT_EQ(ColorAt(icon, 1, 32), kOpaque | kRed);
    const uint32_t sheer = ColorAt(show(MakeApplePng(64, 0x80ff0000)), 32, 32);
    EXPECT_EQ(sheer >> 24, 0x80u);
    EXPECT_GT(sheer >> 16 & 255, 250u);
    EXPECT_EQ(sheer & 0xffff, 0u);
    EXPECT_EQ(ColorOf(MakeArchive({{"Payload/Some App.app/Info.plist", "no icon"}})), 0u);
    // What everybody else writes is all right as well.
    EXPECT_EQ(ColorOf(MakeArchive({{"Payload/A.app/icon.png", MakePng(std::vector(40, kRed))}})), kRed);
}

TEST(App, OfTheShopOfMicrosoftHasAnIcon)
{
    const auto makeApp = [](const std::string& color, const std::vector<uint32_t>& icon) {
        return MakeArchive({
            {"AppxManifest.xml", R"(<Package><Properties><Logo>Assets\Store.png</Logo></Properties><Applications>)"
                                 R"(<Application><uap:VisualElements BackgroundColor=")" +
                                     color +
                                     R"(" Square150x150Logo="Assets\Tile.png" Square44x44Logo="Assets\App.png"/>)"
                                     "</Application></Applications></Package>"},
            {"Assets/Store.png", MakePng(kGreen)},
            {"Assets/Tile.scale-400.png", MakePng(kGreen)},
            {"Assets/App.scale-100.png", MakePng(kBlue)},
            {"Assets/App.targetsize-256.png", MakeSheerPng(icon)},
            {"Assets/App.scale-400.png", MakePng(kBlue)},
            {"Assets/App.targetsize-512_contrast-black.png", MakePng(kGreen)},
        });
    };
    EXPECT_EQ(ColorOf(makeApp("transparent", {kOpaque | kRed})), kRed) << "the largest one that is for everybody";
    EXPECT_EQ(ColorOf(makeApp("#FF0000", {0})), kRed) << "behind it";
    EXPECT_EQ(ColorOf(makeApp("transparent", {0xffffffff, 0, 0})), 0x0078d4u)
        << "White ones cannot be seen without it.";
    const std::string bundle = MakeArchive({
        {"AppxMetadata/AppxBundleManifest.xml",
         R"(<Bundle><Packages><Package Type="resource" FileName="pictures.msix"/>)"
         R"(<Package Type="application" FileName="x64.msix"/></Packages></Bundle>)"},
        {"pictures.msix", "nothing"},
        {"x64.msix", makeApp("transparent", {kOpaque | kRed})},
    });
    EXPECT_EQ(ColorOf(bundle), kRed);
}

TEST(App, IsMadeOfPackages)
{
    const auto makePackage = [](const std::string& icon) {
        return MakeArchive(
            {{"Some.Library.nuspec", "<package><metadata><id>Some</id>" + icon + "</metadata></package>"},
             {"images/icon.png", MakePng(kRed)},
             {"lib/other.png", MakePng(kBlue)}});
    };
    EXPECT_EQ(ColorOf(makePackage(R"(<icon>images\icon.png</icon>)")), kRed);
    EXPECT_EQ(ColorOf(makePackage("")), 0u);
}

TEST(App, OfAMacHasAnIcon)
{
    EXPECT_EQ(ColorOf(MakeMacIcon({{"TOC ", "text"}, {"ic07", MakePng(kBlue)}, {"ic09", MakePng(kRed)}})), kRed);
    // The old ones only have pixels, first all of their red, then the green and the blue. What repeats is there once.
    const auto repeat = [](int count, uint8_t value) {
        std::string packed;
        for (; count > 2; count -= std::min(count, 130))
        {
            packed += static_cast<char>(std::min(count, 130) - 3 + 0x80);
            packed += static_cast<char>(value);
        }
        return packed + (count > 0 ? static_cast<char>(count - 1) + std::string(count, static_cast<char>(value)) : "");
    };
    for (const auto& [name, opacity, width] :
         {std::tuple("is32", "s8mk", 16), std::tuple("il32", "l8mk", 32), std::tuple("it32", "t8mk", 128)})
    {
        const int count = width * width;
        const std::string before(width == 128 ? 4 : 0, '\0');
        std::string sheer(count, '\xff');
        sheer.back() = 0;
        const lc::Picture picture = Show(MakeMacIcon(
            {{name, before + repeat(count, 255) + repeat(count, 128) + repeat(count, 0)}, {opacity, sheer}}));
        ASSERT_EQ(picture.width, width);
        EXPECT_EQ(ColorAt(picture, 0, 0), kOpaque | 0xff8000) << name;
        EXPECT_EQ(ColorAt(picture, width - 2, width - 1), kOpaque | 0xff8000) << name;
        EXPECT_EQ(ColorAt(picture, width - 1, width - 1), 0u) << name;
    }
    EXPECT_EQ(ColorOf(MakeMacIcon({{"name", "text"}})), 0u);
}

TEST(App, IsAGameForTheNintendoDs)
{
    std::string game(0x200, '\0');
    game.replace(0x68, 4, Bytes(0x200u));
    game.replace(0x15c, 2, Bytes(uint16_t{0xcf56}));
    std::string icon(0x240, '\0');
    // Of the second pixel in the second square, and the last one of all
    icon[0x20 + 32] = 0x10;
    icon[0x20 + 511] = 0x20;
    icon.replace(0x222, 4, Bytes(uint16_t{0x001f}) + Bytes(uint16_t{0x7c00}));
    const lc::Picture picture = Show(game + icon);
    ASSERT_EQ(picture.width, 256);
    EXPECT_EQ(ColorAt(picture, 9 * 8 + 4, 4), kOpaque | kRed);
    EXPECT_EQ(ColorAt(picture, 8 * 8 + 4, 4), 0u);
    EXPECT_EQ(ColorAt(picture, 255, 255), kOpaque | kBlue);
    EXPECT_EQ(ColorOf(game), 0u);
}

TEST(App, IsAGameForOtherConsoles)
{
    const std::string png = MakePng(kRed);
    // Of the PSP: where the parts are, of which the second one is the icon
    std::string psp = "\0PBP"s + Bytes(0x10000u) + Bytes(40u) + Bytes(44u);
    for (int i = 0; i < 6; ++i)
    {
        psp += Bytes(static_cast<uint32_t>(44 + png.size()));
    }
    EXPECT_EQ(ColorOf(psp + "info" + png + std::string(64, '\0')), kRed);
    EXPECT_EQ(ColorOf(MakeArchive({{"sce_sys/param.sfo", "info"}, {"sce_sys/icon0.png", png}})), kRed);
    // Of the Switch: a list behind the program
    std::string program(64, '\0');
    program.replace(16, 4, "NRO0");
    program.replace(24, 4, Bytes(64u));
    EXPECT_EQ(
        ColorOf(program + "ASET" + Bytes(0u) + Bytes(uint64_t{24}) + Bytes(static_cast<uint64_t>(png.size())) + png),
        kRed);
    EXPECT_EQ(ColorOf(program), 0u);

    // Of the Nintendo 3DS: 48 by 48 pixels in squares, whose first ones go across, down, and to the third corner
    std::string about(0x36c0, '\0');
    about.replace(0, 4, "SMDH");
    about.replace(0x24c0 + 2, 6, Bytes(uint16_t{0xf800}) + Bytes(uint16_t{0x001f}) + Bytes(uint16_t{0x07e0}));
    std::string homebrew = "3DSX" + std::string(28, '\0') + Bytes(64u) + Bytes(static_cast<uint32_t>(about.size()));
    homebrew.resize(64);
    // There, it comes last, and all parts begin at multiples of 64.
    std::string game = Bytes(0x2020u) + Bytes(0u) + Bytes(10u) + Bytes(100u) + Bytes(1u) +
                       Bytes(static_cast<uint32_t>(0x400 + about.size())) + Bytes(64u);
    game.resize(0x2040 + 64 + 128 + 64 + 64 + 0x400);
    for (const std::string& file : {homebrew + about, game + about})
    {
        const lc::Picture picture = Show(file);
        ASSERT_EQ(picture.width, 192);
        EXPECT_EQ(ColorAt(picture, 1, 1), kOpaque);
        EXPECT_EQ(ColorAt(picture, 5, 1), kOpaque | kRed);
        EXPECT_EQ(ColorAt(picture, 1, 5), kOpaque | kBlue);
        EXPECT_EQ(ColorAt(picture, 5, 5), kOpaque | kGreen);
    }
}

// --- Games ----------------------------------------------------------------------------------------------------------

TEST(App, ChangesMinecraft)
{
    const std::string pack = MakeArchive({{"manifest.json", "{}"}, {"pack_icon.png", MakePng(kRed)}});
    EXPECT_EQ(ColorOf(pack), kRed);
    EXPECT_EQ(ColorOf(MakeArchive({{"behaviour/manifest.json", "{}"}, {"behaviour/pack_icon.png", MakePng(kRed)}})),
              kRed);
    EXPECT_EQ(ColorOf(MakeArchive({{"one.mcpack", MakeArchive({{"manifest.json", "{}"}})}, {"two.mcpack", pack}})),
              kRed)
        << "Several packs can be in another one.";
    EXPECT_EQ(ColorOf(MakeArchive({{"level.dat", "a world"}, {"world_icon.jpeg", MakePng(kRed)}})), kRed);

    const std::vector<ArchivedFile> descriptions = {
        {"fabric.mod.json", R"({"id": "one", "icon": "assets/one/logo.png"})"},
        {"fabric.mod.json", R"({"id": "one", "icon": {"32": "other.png", "128": "assets/one/logo.png"}})"},
        {"quilt.mod.json", R"({"quilt_loader": {"metadata": {"icon": "assets/one/logo.png"}}})"},
        {"META-INF/mods.toml", "[[mods]]\nmodId=\"one\"\nlogoFile = \"assets/one/logo.png\" #optional\n"},
        {"META-INF/neoforge.mods.toml", "[[mods]]\nlogoFile='assets/one/logo.png'\n"},
        {"mcmod.info", "[{\"modid\": \"one\", \"logoFile\": \"/assets/one/logo.png\"}]"},
    };
    for (const ArchivedFile& description : descriptions)
    {
        EXPECT_EQ(ColorOf(MakeArchive({{"META-INF/MANIFEST.MF", "text"},
                                       description,
                                       {"other.png", MakePng(kBlue)},
                                       {"assets/one/logo.png", MakePng(kRed)}})),
                  kRed)
            << description.content;
    }
    // Some only say it in the name of the picture.
    EXPECT_EQ(ColorOf(MakeArchive({{"META-INF/mods.toml", "[[mods]]\n"},
                                   {"assets/one/textures/icon.png", MakePng(kBlue)},
                                   {"assets/one/icon.png", MakePng(kRed)}})),
              kRed);
    EXPECT_EQ(ColorOf(MakeArchive({{"META-INF/MANIFEST.MF", "text"}, {"one.class", "a program"}})), 0u);
}

// Everybody is 40 points wide and 20 high, and the right half is green.
std::vector<ArchivedFile> MakeActors(const std::string& description, const std::string& actor,
                                     const std::string& background)
{
    return {{"project.json", description},
            {background, R"(<svg xmlns="http://www.w3.org/2000/svg" width="480" height="360"><rect width="480" )"
                         R"(height="360" fill="#0000ff"/></svg>)"},
            {actor,
             R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="-20 -10 40 20"><rect x="-20" y="-10" )"
             R"(width="20" height="20" fill="#ff0000"/><rect y="-10" width="20" height="20" fill="#00ff00"/></svg>)"}};
}

TEST(App, IsAGameOfAChild)
{
    struct Case
    {
        const char* style;
        const char* oldStyle;
        int direction;
        std::array<uint32_t, 4> around; // the colours at the left, at the right, above and below
    };
    constexpr Case kCases[] = {
        {"all around", "normal", 90, {kRed, kGreen, kBlue, kBlue}},
        {"all around", "normal", 0, {kBlue, kBlue, kGreen, kRed}},
        {"all around", "normal", -90, {kGreen, kRed, kBlue, kBlue}},
        {"left-right", "leftRight", -90, {kGreen, kRed, kBlue, kBlue}},
        {"left-right", "leftRight", 45, {kRed, kGreen, kBlue, kBlue}},
        {"don't rotate", "none", -90, {kRed, kGreen, kBlue, kBlue}},
    };
    for (const Case& each : kCases)
    {
        const std::string game = std::format(
            R"({{"targets": [{{"isStage": false, "layerOrder": 1, "visible": true, "x": 100, "y": 50, "size": 200,)"
            R"("direction": {}, "rotationStyle": "{}", "currentCostume": 1, "costumes": [{{}}, {{"assetId": "one",)"
            R"("dataFormat": "svg", "rotationCenterX": 0, "rotationCenterY": 0}}]}},)"
            R"({{"isStage": false, "layerOrder": 2, "visible": false, "costumes": [{{"md5ext": "one.svg"}}]}},)"
            R"({{"isStage": true, "layerOrder": 0, "currentCostume": 0, "costumes": [{{"md5ext": "back.svg",)"
            R"("rotationCenterX": 240, "rotationCenterY": 180}}]}}]}})",
            each.direction, each.style);
        const std::string old = std::format(
            R"({{"objName": "Stage", "currentCostumeIndex": 0, "costumes": [{{"baseLayerID": 1,)"
            R"("rotationCenterX": 240, "rotationCenterY": 180}}], "children": [{{"objName": "one", "scratchX": 100,)"
            R"("scratchY": 50, "scale": 2, "direction": {}, "rotationStyle": "{}", "visible": true,)"
            R"("currentCostumeIndex": 0, "costumes": [{{"baseLayerID": 12, "rotationCenterX": 0,)"
            R"("rotationCenterY": 0}}]}}, {{"target": "Stage", "cmd": "timer", "visible": true}}]}})",
            each.direction, each.oldStyle);
        std::vector<ArchivedFile> older = MakeActors(old, "12.svg", "1.svg");
        older.push_back({"1.wav", "a sound, which has a number as well"});
        older.push_back({"12.mp3", "another one"});
        for (const std::string& file : {MakeArchive(MakeActors(game, "one.svg", "back.svg")), MakeArchive(older)})
        {
            const lc::Picture picture = Show(file);
            ASSERT_EQ(picture.width, 960);
            ASSERT_EQ(picture.height, 720);
            constexpr int kX = 2 * (240 + 100);
            constexpr int kY = 2 * (180 - 50);
            constexpr int kNear = 60; // It is 40 points wide on both sides, and 20 high.
            EXPECT_EQ(ColorAt(picture, kX - kNear, kY), kOpaque | each.around[0]) << each.style << each.direction;
            EXPECT_EQ(ColorAt(picture, kX + kNear, kY), kOpaque | each.around[1]) << each.style << each.direction;
            EXPECT_EQ(ColorAt(picture, kX, kY - kNear), kOpaque | each.around[2]) << each.style << each.direction;
            EXPECT_EQ(ColorAt(picture, kX, kY + kNear), kOpaque | each.around[3]) << each.style << each.direction;
            EXPECT_EQ(ColorAt(picture, 5, 5), kOpaque | kBlue);
        }
    }
    EXPECT_EQ(ColorOf(MakeArchive({{"project.json", R"({"targets": [{"isStage": true, "costumes": []}]})"}})), 0u)
        << "There is nothing on it.";
    EXPECT_EQ(
        ColorOf(MakeArchive({{"project.json", R"({"name": "something else"})"}, {"thumbnail.png", MakePng(kRed)}})),
        kRed);
}

} // namespace
} // namespace lctest
