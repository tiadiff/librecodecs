#include "pch.h"

#include "image/package_icon.h"
#include "common/xml.h"
#include "image/collage.h"
#include "image/open_picture.h"
#include "image/zip_file.h"
#include "office/bytes.h"

#include <algorithm>
#include <charconv>
#include <string>

#include <zlib.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

std::string ToLower(std::string_view text)
{
    std::string result(text);
    std::ranges::transform(result, result.begin(),
                           [](unsigned char letter) { return static_cast<char>(tolower(letter)); });
    return result;
}

void AddNumber(std::vector<uint8_t>& data, uint32_t number)
{
    for (const int shift : {24, 16, 8, 0})
    {
        data.push_back(static_cast<uint8_t>(number >> shift));
    }
}

uint32_t NumberAt(Bytes data, size_t place)
{
    return _byteswap_ulong(At<uint32_t>(data, place));
}

// --- iPhones --------------------------------------------------------------------------------------------------------

// The tools of Apple change PNG files so that a phone can show them sooner. The packed pixels have neither a beginning
// nor an end, red and blue are exchanged, and the colours are multiplied with the opacity. This makes a usual file.
// Empty if it is one already.
std::vector<uint8_t> ToUsualPng(Bytes file)
{
    constexpr size_t kBeginning = 8;
    constexpr size_t kAround = 12; // the length, the name and the checksum of every part
    constexpr std::string_view kChanged = "CgBI";
    constexpr std::string_view kPixels = "IDAT";
    std::vector<uint8_t> result(file.begin(), file.begin() + static_cast<ptrdiff_t>(std::min(kBeginning, file.size())));
    std::vector<uint8_t> packed;
    uint32_t width = 0;
    uint32_t height = 0;
    bool isChanged = false;
    const auto addPart = [&](std::string_view name, Bytes content) {
        AddNumber(result, static_cast<uint32_t>(content.size()));
        const size_t begin = result.size();
        result.insert(result.end(), name.begin(), name.end());
        result.insert(result.end(), content.begin(), content.end());
        AddNumber(result, crc32(0, &result[begin], static_cast<uInt>(result.size() - begin)));
    };
    for (size_t place = kBeginning; place + kAround <= file.size();)
    {
        const size_t length = NumberAt(file, place);
        Require(length <= file.size() - place - kAround);
        const std::string_view name(reinterpret_cast<const char*>(&file[place + 4]), 4);
        const Bytes content = file.subspan(place + 8, length);
        place += kAround + length;
        if (name == kChanged)
        {
            isChanged = true;
        }
        else if (name == kPixels)
        {
            packed.insert(packed.end(), content.begin(), content.end());
        }
        else if (name == "IEND"sv)
        {
            break;
        }
        else
        {
            width = name == "IHDR"sv ? NumberAt(content, 0) : width;
            height = name == "IHDR"sv ? NumberAt(content, 4) : height;
            addPart(name, content);
        }
    }
    if (!isChanged)
    {
        return {};
    }
    constexpr uint32_t kLargest = 4096;
    Require(width > 0 && height > 0 && width <= kLargest && height <= kLargest);
    // The checksum of the pixels is missing as well.
    std::vector<uint8_t> pixels((size_t{width} * 4 + 1) * height);
    z_stream stream{.next_in = packed.data(), .avail_in = static_cast<uInt>(packed.size())};
    THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&stream, -MAX_WBITS) != Z_OK);
    const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
    stream.next_out = pixels.data();
    stream.avail_out = static_cast<uInt>(pixels.size());
    inflate(&stream, Z_FINISH);
    Require(stream.avail_out == 0);
    packed.insert(packed.begin(), {0x78, 0x01});
    AddNumber(packed, adler32(1, pixels.data(), static_cast<uInt>(pixels.size())));
    addPart(kPixels, packed);
    addPart("IEND"sv, {});
    return result;
}

Picture ReadPhoneIcon(const std::vector<uint8_t>& file)
{
    const std::vector<uint8_t> usual = ToUsualPng(file);
    if (usual.empty())
    {
        return OpenPicture(file)->Decode();
    }
    Picture picture = OpenPicture(usual)->Decode();
    for (size_t i = 0; i + 4 <= picture.pixels.size(); i += 4)
    {
        uint8_t* const pixel = &picture.pixels[i];
        std::swap(pixel[0], pixel[2]);
        const int opacity = picture.hasAlpha ? pixel[3] : 255;
        for (int channel = 0; channel < 3 && opacity > 0 && opacity < 255; ++channel)
        {
            pixel[channel] = static_cast<uint8_t>(std::min(pixel[channel] * 255 / opacity, 255));
        }
    }
    return picture;
}

// Null if this is no such app.
std::unique_ptr<PictureReader> OpenPhoneApp(const ZipFile& archive)
{
    constexpr std::string_view kFolder = "payload/";
    constexpr std::string_view kApp = ".app/";
    const ZipFile::Entry* best = archive.Find("iTunesArtwork"); // for the shop
    bool isApp = false;
    for (const ZipFile::Entry& entry : archive.Entries())
    {
        const std::string name = ToLower(entry.name);
        const size_t app = name.starts_with(kFolder) ? name.find(kApp) : name.npos;
        if (app == name.npos)
        {
            continue;
        }
        isApp = true;
        const std::string_view file = std::string_view(name).substr(app + kApp.size());
        const bool isIcon = file.find('/') == file.npos && file.find("icon") != file.npos && file.ends_with(".png");
        const bool isBetter = !best || (best->name != "iTunesArtwork" && entry.size > best->size);
        best = isIcon && isBetter ? &entry : best;
    }
    if (!isApp)
    {
        return nullptr;
    }
    Require(best != nullptr);
    const Picture picture = ReadPhoneIcon(archive.Extract(*best));
    auto icon = std::make_unique<Collage>(picture.width, picture.height);
    icon->Add(picture);
    constexpr float kRound = 0.225f; // as on every iPhone
    icon->Round(kRound);
    return icon;
}

// --- Windows --------------------------------------------------------------------------------------------------------

// How large a version of an icon is, which its name says: "Logo.scale-200.png" or "Logo.targetsize-256.png". 0 if it is
// something else.
int SizeOfVersion(std::string_view name, std::string_view wanted) noexcept
{
    constexpr std::string_view kEnd = ".png";
    const std::string_view stem = wanted.substr(0, wanted.size() - std::min(kEnd.size(), wanted.size()));
    if (!name.starts_with(stem) || !name.ends_with(kEnd) || name.size() < wanted.size())
    {
        return 0;
    }
    const std::string_view about = name.substr(stem.size(), name.size() - stem.size() - kEnd.size());
    if (about.find("contrast"sv) != about.npos || about.find("light"sv) != about.npos)
    {
        return 0; // for people who do not see well, or for a bright background
    }
    const auto numberBehind = [&](std::string_view word) {
        const size_t place = about.find(word);
        int number = 0;
        if (place != about.npos)
        {
            const char* const begin = about.data() + place + word.size();
            std::from_chars(begin, about.data() + about.size(), number);
        }
        return number;
    };
    constexpr int kUsual = 44;
    const int size = numberBehind("targetsize-"sv);
    const int scale = numberBehind("scale-"sv);
    return size > 0 ? size : scale > 0 ? scale * kUsual / 100 : about.empty() ? kUsual : 0;
}

const ZipFile::Entry* FindBestVersion(const ZipFile& archive, std::string_view path)
{
    std::string wanted = ToLower(path);
    std::ranges::replace(wanted, '\\', '/');
    const ZipFile::Entry* best = nullptr;
    int largest = 0;
    for (const ZipFile::Entry& entry : archive.Entries())
    {
        const int size = wanted.empty() ? 0 : SizeOfVersion(ToLower(entry.name), wanted);
        best = size > largest ? &entry : best;
        largest = std::max(largest, size);
    }
    return best;
}

// White icons are made for a coloured background.
bool IsBright(const Picture& picture) noexcept
{
    uint64_t all = 0;
    uint64_t bright = 0;
    for (size_t i = 0; i + 4 <= picture.pixels.size(); i += 4)
    {
        const uint8_t* const pixel = &picture.pixels[i];
        const uint32_t opacity = picture.hasAlpha ? pixel[3] : 255u;
        constexpr int kBright = 225;
        all += opacity;
        bright += std::min({pixel[0], pixel[1], pixel[2]}) > kBright ? opacity : 0;
    }
    return 10 * bright > 9 * all;
}

std::unique_ptr<PictureReader> OpenStoreApp(const ZipFile& archive, const Xml& manifest)
{
    const Xml& app = manifest.Find("Applications").Find("Application").Find("VisualElements");
    const ZipFile::Entry* icon = nullptr;
    for (const std::string_view path : {app["Square44x44Logo"], app["Square30x30Logo"], app["Square150x150Logo"],
                                        app["Logo"], manifest.Find("Properties").Find("Logo").Text()})
    {
        icon = icon ? icon : FindBestVersion(archive, path);
    }
    Require(icon != nullptr);
    const Picture picture = OpenPicture(archive.Extract(*icon))->Decode();
    auto collage = std::make_unique<Collage>(picture.width, picture.height);
    const std::string_view color = app["BackgroundColor"];
    uint32_t background = 0;
    if (color.starts_with('#') && color.size() == 7)
    {
        std::from_chars(color.data() + 1, color.data() + color.size(), background, 16);
        background |= 0xff000000;
    }
    if (background == 0 && IsBright(picture))
    {
        background = 0xff0078d4; // the usual one of Windows
    }
    collage->Fill(background);
    collage->Add(picture);
    return collage;
}

Xml ReadText(const ZipFile& archive, const ZipFile::Entry& entry, std::vector<uint8_t>& data)
{
    data = archive.Extract(entry);
    return Xml::Parse({reinterpret_cast<const char*>(data.data()), data.size()});
}

// Null if it is none.
std::unique_ptr<PictureReader> OpenStorePackage(const ZipFile& archive)
{
    std::vector<uint8_t> data;
    if (const ZipFile::Entry* const about = archive.Find("AppxManifest.xml"))
    {
        return OpenStoreApp(archive, ReadText(archive, *about, data));
    }
    const ZipFile::Entry* const bundle = archive.Find("AppxMetadata/AppxBundleManifest.xml");
    if (!bundle)
    {
        return nullptr;
    }
    // There is one for every kind of processor, and others that only have pictures.
    const Xml list = ReadText(archive, *bundle, data);
    for (const Xml& package : list.Find("Packages").Items())
    {
        const ZipFile::Entry* const app =
            package["Type"] == "application"sv ? archive.Find(std::string(package["FileName"])) : nullptr;
        if (app)
        {
            const std::vector<uint8_t> inside = archive.Extract(*app);
            const InnerZipFile file(inside);
            const ZipFile::Entry* const about = (*file).Find("AppxManifest.xml");
            Require(about != nullptr);
            std::vector<uint8_t> text;
            return OpenStoreApp(*file, ReadText(*file, *about, text));
        }
    }
    THROW_HR(WINCODEC_ERR_BADIMAGE);
}

// --- Parts for programs ---------------------------------------------------------------------------------------------

// Null if it is none.
std::unique_ptr<PictureReader> OpenLibraryPackage(const ZipFile& archive)
{
    const auto isAbout = [](const ZipFile::Entry& entry) {
        return entry.name.find('/') == entry.name.npos && entry.name.ends_with(".nuspec");
    };
    const auto about = std::ranges::find_if(archive.Entries(), isAbout);
    if (about == archive.Entries().end())
    {
        return nullptr;
    }
    std::vector<uint8_t> data;
    std::string name(ReadText(archive, *about, data).Find("metadata").Find("icon").Text());
    std::ranges::replace(name, '\\', '/');
    const ZipFile::Entry* const icon = name.empty() ? nullptr : archive.Find(name);
    Require(icon != nullptr);
    return OpenPicture(archive.Extract(*icon));
}

} // namespace

std::unique_ptr<PictureReader> OpenIconOfPackage(const ZipFile& archive)
{
    if (auto app = OpenPhoneApp(archive))
    {
        return app;
    }
    if (auto app = OpenStorePackage(archive))
    {
        return app;
    }
    return OpenLibraryPackage(archive);
}

} // namespace lc
