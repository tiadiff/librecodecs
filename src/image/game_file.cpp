#include "pch.h"

#include "image/game_file.h"
#include "common/unpack.h"
#include "image/collage.h"
#include "image/open_picture.h"
#include "office/bytes.h"

#include <algorithm>
#include <charconv>
#include <map>
#include <string>

#include <zlib.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

std::string_view ToText(Bytes data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

// --- Unreal ---------------------------------------------------------------------------------------------------------

// The number behind "5." in the name of the version. 0 if it is an older one, or nobody knows.
int VersionOfUnreal(std::string_view text) noexcept
{
    constexpr std::string_view kName = "++UE5+Release-5.";
    const size_t place = text.find(kName);
    int version = 0;
    if (place != text.npos)
    {
        std::from_chars(text.data() + place + kName.size(), text.data() + text.size(), version);
    }
    return version;
}

void SwapRedAndBlue(Picture& picture) noexcept
{
    for (size_t i = 0; i + 4 <= picture.pixels.size(); i += 4)
    {
        std::swap(picture.pixels[i], picture.pixels[i + 2]);
    }
}

// --- Unity ----------------------------------------------------------------------------------------------------------

// Goes through an archive that is packed as a whole. Nobody can jump in it.
class PackedArchive
{
public:
    explicit PackedArchive(AVIOContext* file) : m_file(file), m_buffer(64 * 1024)
    {
        avio_seek(file, 0, SEEK_SET);
        THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&m_stream, 16 + MAX_WBITS) != Z_OK);
    }
    ~PackedArchive() { inflateEnd(&m_stream); }
    PackedArchive(const PackedArchive&) = delete;
    PackedArchive& operator=(const PackedArchive&) = delete;

    // The name of the next file. Nothing at the end, or where the archive is damaged.
    std::optional<std::string> Next()
    {
        constexpr size_t kBlock = 512;
        std::array<uint8_t, kBlock> head{};
        Skip(m_left + m_behind);
        if (Read(head) < head.size() || head[0] == 0)
        {
            return std::nullopt;
        }
        // The length is written with eight digits.
        const std::string_view digits = ToText(head).substr(124, 12);
        const size_t begin = std::min(digits.find_first_not_of(" 0"), digits.size());
        m_left = 0;
        std::from_chars(digits.data() + begin, digits.data() + digits.size(), m_left, 8);
        m_behind = (kBlock - m_left % kBlock) % kBlock;
        const std::string_view name = ToText(head).substr(0, 100);
        return std::string(name.substr(0, name.find('\0')));
    }

    size_t Size() const noexcept { return m_left; }
    size_t All() const noexcept { return m_stream.total_out; }

    // Everything in this file
    std::vector<uint8_t> Extract()
    {
        std::vector<uint8_t> data(m_left);
        data.resize(Read(data));
        m_left = 0;
        return data;
    }

private:
    size_t Read(std::span<uint8_t> data)
    {
        m_stream.next_out = data.data();
        m_stream.avail_out = static_cast<uInt>(data.size());
        while (m_stream.avail_out > 0 && !m_isAtEnd)
        {
            if (m_stream.avail_in == 0)
            {
                const int read = avio_read_partial(m_file, m_buffer.data(), static_cast<int>(m_buffer.size()));
                m_stream.next_in = m_buffer.data();
                m_stream.avail_in = static_cast<uInt>(std::max(read, 0));
                m_isAtEnd = read <= 0;
            }
            m_isAtEnd = m_isAtEnd || inflate(&m_stream, Z_NO_FLUSH) != Z_OK;
        }
        return data.size() - m_stream.avail_out;
    }

    void Skip(size_t length)
    {
        std::array<uint8_t, 32 * 1024> unused;
        while (length > 0 && !m_isAtEnd)
        {
            length -= Read(std::span(unused).first(std::min(length, unused.size())));
        }
    }

    AVIOContext* const m_file;
    std::vector<uint8_t> m_buffer;
    z_stream m_stream{};
    size_t m_left = 0;   // of the current file
    size_t m_behind = 0; // until the next one
    bool m_isAtEnd = false;
};

// Everything in a package has a folder, whose name is a number with 32 digits.
constexpr size_t kNumber = 32;

std::string_view WithoutPoint(std::string_view name) noexcept
{
    name.remove_prefix(name.starts_with("./"sv) ? 2 : 0);
    return name;
}

bool IsInFolder(std::string_view name) noexcept
{
    const auto isDigit = [](char letter) { return isxdigit(static_cast<unsigned char>(letter)) != 0; };
    return name.size() > kNumber && name[kNumber] == '/' && std::ranges::all_of(name.substr(0, kNumber), isDigit);
}

// What says most about a package comes first: finished things, then models, and what they are made of.
int ImportanceOf(std::string_view file)
{
    std::string extension(file.substr(std::min(file.rfind('.'), file.size())));
    std::ranges::transform(extension, extension.begin(),
                           [](unsigned char letter) { return static_cast<char>(tolower(letter)); });
    constexpr std::string_view kModels[] = {".fbx", ".obj", ".blend", ".vrm", ".glb", ".dae"};
    return extension == ".prefab"                                       ? 0
           : std::ranges::find(kModels, extension) != std::end(kModels) ? 1
           : extension == ".mat"                                        ? 2
                                                                        : 3;
}

// Some things look like nothing, for example a sound.
bool IsEmpty(const Picture& picture) noexcept
{
    std::array<uint8_t, 4> least = {255, 255, 255, 255};
    std::array<uint8_t, 4> most{};
    for (size_t i = 0; i < picture.pixels.size(); ++i)
    {
        least[i % 4] = std::min(least[i % 4], picture.pixels[i]);
        most[i % 4] = std::max(most[i % 4], picture.pixels[i]);
    }
    constexpr int kSame = 12;
    return std::ranges::all_of(std::array{0, 1, 2, 3}, [&](int i) { return most[i] - least[i] < kSame; });
}

struct Preview
{
    std::string name;
    std::vector<uint8_t> file;
    size_t order = 0;
};

// Beside each other, or the only one
std::unique_ptr<PictureReader> Arrange(const std::vector<Picture>& pictures)
{
    constexpr int kSide = 256;
    constexpr int kGap = 6;
    constexpr int kInRow = 2;
    constexpr int kCell = (kSide - kGap) / kInRow;
    const bool isOne = pictures.size() < size_t{kInRow} * kInRow;
    auto collage = isOne ? std::make_unique<Collage>(pictures[0].width, pictures[0].height)
                         : std::make_unique<Collage>(kSide, kSide);
    if (isOne)
    {
        collage->Add(pictures[0]);
        return collage;
    }
    for (int i = 0; i < kInRow * kInRow; ++i)
    {
        const Picture& picture = pictures[static_cast<size_t>(i)];
        const float scale =
            static_cast<float>(kCell) / static_cast<float>(std::max({picture.width, picture.height, 1}));
        const auto middleOf = [&](int index, int length) {
            const float unused = static_cast<float>(kCell) - scale * static_cast<float>(length);
            return static_cast<float>(index * (kCell + kGap)) + unused / 2;
        };
        collage->Add(picture, {.xx = scale,
                               .yy = scale,
                               .left = middleOf(i % kInRow, picture.width),
                               .top = middleOf(i / kInRow, picture.height)});
    }
    return collage;
}

} // namespace

bool IsUnrealAsset(std::span<const uint8_t> beginning) noexcept
{
    constexpr uint32_t kMark = 0x9e2a83c1;
    return AtOrZero<uint32_t>(beginning, 0) == kMark;
}

std::unique_ptr<PictureReader> OpenUnrealAsset(std::span<const uint8_t> file)
{
    // In front of the picture, there are its width, its height, and how long it is.
    constexpr size_t kHeader = 12;
    constexpr std::string_view kPng = "\x89PNG\r\n\x1a\n";
    constexpr std::string_view kJpeg = "\xff\xd8\xff";
    const std::string_view text = ToText(file);
    for (const std::string_view mark : {kPng, kJpeg})
    {
        for (size_t place = text.find(mark); place != text.npos; place = text.find(mark, place + 1))
        {
            constexpr int kLargest = 4096;
            const size_t header = std::max(place, kHeader) - kHeader;
            const int width = AtOrZero<int>(file, header);
            const int height = AtOrZero<int>(file, header + 4);
            const auto length = AtOrZero<uint32_t>(file, header + 8);
            const bool isThumbnail = place >= kHeader && width > 0 && width <= kLargest && height != 0 &&
                                     height >= -kLargest && height <= kLargest && length > 0 &&
                                     length <= file.size() - place;
            if (!isThumbnail)
            {
                continue;
            }
            Picture picture = OpenPicture(file.subspan(place, length))->Decode();
            // Red and blue are the other way round in all PNG files, and in the JPEG files of newer versions.
            constexpr int kLastRight = 7;
            if (mark == kPng || VersionOfUnreal(text) > kLastRight)
            {
                SwapRedAndBlue(picture);
            }
            auto collage = std::make_unique<Collage>(picture.width, picture.height);
            collage->Add(picture);
            return collage;
        }
    }
    THROW_HR(WINCODEC_ERR_BADIMAGE);
}

bool IsUnityPackage(std::span<const uint8_t> beginning) noexcept
try
{
    constexpr size_t kBlock = 512;
    constexpr size_t kMostBlocks = 3; // A Mac begins with the folder in which all others are.
    if (!IsPacked(beginning))
    {
        return false;
    }
    const std::vector<uint8_t> first = UnpackBeginning(beginning, kMostBlocks * kBlock);
    for (size_t place = 0; place + kBlock <= first.size(); place += kBlock)
    {
        const std::string_view whole = ToText(first).substr(place, 100);
        const std::string_view name = WithoutPoint(whole.substr(0, whole.find('\0')));
        if (IsInFolder(std::string(name) + "/") || name == ".icon.png"sv)
        {
            return true;
        }
        if (!name.empty() && name != "."sv)
        {
            return false;
        }
    }
    return false;
}
catch (...)
{
    LOG_CAUGHT_EXCEPTION();
    return false;
}

std::unique_ptr<PictureReader> OpenUnityPackage(AVIOContext* file)
{
    constexpr size_t kMostFiles = 100'000;
    constexpr size_t kLargestFile = 1'000'000; // The pictures have 128 pixels.
    constexpr size_t kEnough = 4;
    constexpr size_t kMostPreviews = 1000;
    constexpr size_t kFarthest = size_t{1} << 30;
    std::map<std::string, Preview> previews; // by their folder
    size_t good = 0;
    PackedArchive archive(file);
    for (size_t i = 0; i < kMostFiles && good < kEnough && archive.All() < kFarthest; ++i)
    {
        const std::optional<std::string> entry = archive.Next();
        if (!entry)
        {
            break;
        }
        const std::string_view name = WithoutPoint(*entry);
        const bool isIcon = name == ".icon.png"sv;
        const std::string_view kind = IsInFolder(name) ? name.substr(kNumber + 1) : std::string_view();
        const bool isWanted = isIcon || kind == "pathname"sv || kind == "preview.png"sv;
        if (!isWanted || archive.Size() > kLargestFile || previews.size() > kMostPreviews)
        {
            continue;
        }
        std::vector<uint8_t> content = archive.Extract();
        if (isIcon) // of the shop of Unity
        {
            return OpenPicture(content);
        }
        Preview& preview = previews[std::string(name.substr(0, kNumber))];
        preview.order = previews.size();
        if (kind == "pathname"sv)
        {
            preview.name = ToText(content).substr(0, ToText(content).find('\n'));
        }
        else
        {
            preview.file = std::move(content);
        }
        good += !preview.name.empty() && !preview.file.empty() && ImportanceOf(preview.name) == 0 ? 1 : 0;
    }

    std::vector<const Preview*> order;
    for (const auto& [folder, preview] : previews)
    {
        if (!preview.file.empty())
        {
            order.push_back(&preview);
        }
    }
    std::ranges::sort(order, [](const Preview* one, const Preview* other) {
        return std::pair(ImportanceOf(one->name), one->order) < std::pair(ImportanceOf(other->name), other->order);
    });
    std::vector<Picture> pictures;
    for (const Preview* const preview : order)
    {
        try
        {
            Picture picture = OpenPicture(preview->file)->Decode();
            if (!IsEmpty(picture))
            {
                pictures.push_back(std::move(picture));
            }
        }
        CATCH_LOG(); // There are others.
        if (pictures.size() == kEnough)
        {
            break;
        }
    }
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, pictures.empty());
    return Arrange(pictures);
}

} // namespace lc
