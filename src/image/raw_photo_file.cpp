#include "pch.h"

#include "image/raw_photo_file.h"
#include "image/heif_file.h"

#include <set>
#include <string_view>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

// The properties that matter here.
enum Tag : uint16_t
{
    kPanasonicPhoto = 46,
    kSubfileType = 254,
    kImageWidth = 256,
    kImageLength = 257,
    kBitsPerSample = 258,
    kCompression = 259,
    kPhotometric = 262,
    kDescription = 270,
    kMake = 271,
    kModel = 272,
    kStripOffsets = 273,
    kOrientation = 274,
    kSamplesPerPixel = 277,
    kStripByteCounts = 279,
    kPanasonicSecondPhoto = 295,
    kSoftware = 305,
    kDateTime = 306,
    kArtist = 315,
    kTileOffsets = 324,
    kTileByteCounts = 325,
    kSubdirectories = 330,
    kJpegTables = 347,
    kJpegOffset = 513,
    kJpegSize = 514,
    kCopyright = 33432,
    kLeafData = 34310,
    kExifDirectory = 34665,
    kGpsDirectory = 34853,
    kOriginalDateTime = 36867,
    kMakerNote = 37500,
    kColorSpace = 40961,
    kInteroperability = 40965,
    kDngVersion = 50706,
    kOldestDngVersion = 50707,
    kPrivateData = 50740,
    kPreviewProgram = 50966,
    kPreviewColors = 50970,
    kLocalTones = 52525,
};

// Ways to say that the numbers come from a sensor.
constexpr int kColorFilterArray = 32803;
constexpr int kLinearRaw = 34892;

// Pictures that are no photos: what is sky or skin, how far away everything is, and other versions of the same photo.
constexpr int kOtherKinds[] = {4, 5, 8, 9, 0x10001, 0x10004};

constexpr int kUncompressed = 1;
constexpr int kJpegXlCompression = 52546;
constexpr int kRedGreenBlue = 2; // what the numbers of an ordinary picture are

// If the longer side of the best photo is shorter than this, there may be a better one that nothing points to.
constexpr int kGoodSize = 1000;

// Damaged files could keep us busy forever.
constexpr size_t kMostDirectories = 32;
constexpr size_t kMostPhotos = 16;
constexpr int kMostTries = 2000;
constexpr int64_t kLargestStructure = 8 * 1024 * 1024;
constexpr size_t kLongestProperty = 64 * 1024;

struct JpegHeader
{
    int width = 0;
    int height = 0;
    int64_t data = 0; // where the picture begins
    std::vector<uint8_t> profile;
    std::vector<uint8_t> exif;
};

std::vector<uint8_t> ReadBlock(AVIOContext* file, int64_t place, int64_t size)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size < 0 || size > INT_MAX || avio_seek(file, place, SEEK_SET) < 0);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size > 0 && avio_read(file, data.data(), static_cast<int>(size)) != size);
    return data;
}

bool StartsWith(std::span<const uint8_t> data, std::string_view text) noexcept
{
    return data.size() >= text.size() && memcmp(data.data(), text.data(), text.size()) == 0;
}

// Reads what a JPEG file says before the picture begins. Returns nothing when there is none, or when it is not a photo
// for people: what comes from the sensor is often stored as a kind of JPEG as well, one without losses.
std::optional<JpegHeader> ReadJpegHeader(AVIOContext* file, int64_t place)
{
    constexpr int kBeginning = 0xd8;
    constexpr int kFirstFrame = 0xc0;
    constexpr int kLastLossyFrame = 0xc2;
    constexpr int kLastFrame = 0xcf;
    constexpr int kTables[] = {0xc4, 0xcc};
    constexpr int kFirstWithoutLength = 0xd0;
    constexpr int kLastWithoutLength = 0xd9;
    constexpr int kScan = 0xda;
    constexpr int kExif = 0xe1;
    constexpr int kProfile = 0xe2;
    constexpr int kMostSegments = 500;

    // The first byte does not have to be right: Minolta and Epson have overwritten it.
    if (avio_seek(file, place + 1, SEEK_SET) < 0 || avio_r8(file) != kBeginning)
    {
        return std::nullopt;
    }
    JpegHeader header;
    for (int i = 0; i < kMostSegments; ++i)
    {
        if (avio_r8(file) != 0xff)
        {
            return std::nullopt;
        }
        int marker = avio_r8(file);
        while (marker == 0xff)
        {
            marker = avio_r8(file);
        }
        const int length = avio_rb16(file) - 2;
        if (marker == 0 || (marker >= kFirstWithoutLength && marker <= kLastWithoutLength) || length < 0 ||
            avio_feof(file))
        {
            return std::nullopt;
        }
        const int64_t next = avio_tell(file) + length;
        if (marker == kScan)
        {
            header.data = next;
            return header.width > 0 ? std::optional(std::move(header)) : std::nullopt;
        }
        if (marker >= kFirstFrame && marker <= kLastFrame && std::ranges::find(kTables, marker) == std::end(kTables))
        {
            const int bits = avio_r8(file);
            header.height = avio_rb16(file);
            header.width = avio_rb16(file);
            const int components = avio_r8(file);
            if (marker > kLastLossyFrame || bits != 8 || (components != 1 && components != 3) || header.width == 0 ||
                header.height == 0)
            {
                return std::nullopt;
            }
        }
        else if (marker == kExif || marker == kProfile)
        {
            const std::vector<uint8_t> data = ReadBlock(file, avio_tell(file), length);
            constexpr auto kExifName = "Exif\0\0"sv;
            constexpr auto kProfileName = "ICC_PROFILE\0"sv;
            constexpr size_t kProfileHeader = kProfileName.size() + 2; // which part it is, and how many there are
            if (marker == kExif && StartsWith(data, kExifName) && header.exif.empty())
            {
                header.exif.assign(data.begin() + kExifName.size(), data.end());
            }
            else if (marker == kProfile && StartsWith(data, kProfileName) && data.size() > kProfileHeader)
            {
                header.profile.insert(header.profile.end(), data.begin() + kProfileHeader, data.end());
            }
        }
        if (avio_seek(file, next, SEEK_SET) < 0)
        {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

// What a JPEG file begins with, apart from the first byte. One of these has to follow, which all are followed by more.
size_t FindBeginning(std::string_view content) noexcept
{
    constexpr auto kNext = "\xdb\xe0\xe1\xc4\xc0"sv;
    size_t place = content.find("\xd8\xff"sv);
    while (place != content.npos && (place + 2 >= content.size() || kNext.find(content[place + 2]) == kNext.npos))
    {
        place = content.find("\xd8\xff"sv, place + 1);
    }
    return place;
}

// Where some bytes are, if they are between two places of a file.
template <typename Search>
std::optional<int64_t> Find(AVIOContext* file, int64_t begin, int64_t end, size_t length, Search search)
{
    std::vector<char> block(256 * 1024);
    size_t kept = 0; // from the block before, because what is searched may be in both
    if (avio_seek(file, begin, SEEK_SET) < 0)
    {
        return std::nullopt;
    }
    while (begin < end)
    {
        const int64_t size = std::min(end - begin, static_cast<int64_t>(block.size() - kept));
        const int read = avio_read(file, reinterpret_cast<uint8_t*>(block.data() + kept), static_cast<int>(size));
        if (read <= 0)
        {
            break;
        }
        const std::string_view content(block.data(), kept + static_cast<size_t>(read));
        if (const size_t found = search(content); found != content.npos)
        {
            return begin - static_cast<int64_t>(kept) + static_cast<int64_t>(found);
        }
        begin += read;
        kept = std::min(length - 1, content.size());
        memmove(block.data(), content.data() + content.size() - kept, kept);
    }
    return std::nullopt;
}

std::optional<int64_t> Find(AVIOContext* file, int64_t begin, int64_t end, std::string_view bytes)
{
    return Find(file, begin, end, bytes.size(), [=](std::string_view content) { return content.find(bytes); });
}

// Whether a property tells how a photo was taken, and belongs into the directory that Exif has for that.
bool IsAboutTheShot(uint16_t tag) noexcept
{
    constexpr std::pair<uint16_t, uint16_t> kRanges[] = {{33434, 33434}, {33437, 33437}, {34850, 34852},
                                                         {34854, 34869}, {36864, 37396}, {40960, 42240}};
    return std::ranges::any_of(kRanges, [&](const auto& range) { return tag >= range.first && tag <= range.second; });
}

} // namespace

RawPhotoFile::RawPhotoFile(InputStream& input) : m_file(input.Context()), m_size(avio_size(m_file))
{
    constexpr size_t kBeginning = 32;
    const std::vector<uint8_t> beginning = ReadBlock(m_file, 0, std::min<int64_t>(m_size, kBeginning));
    const std::span<const uint8_t> data(beginning);
    THROW_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, data.size() < kBeginning);
    if (StartsWith(data, "II*\0"sv) || StartsWith(data, "MM\0*"sv))
    {
        ReadTiff(0, StartsWith(data.subspan(8), "CR\2"));
    }
    else if (StartsWith(data, "IIRO") || StartsWith(data, "IIRS") || StartsWith(data, "MMOR") ||
             StartsWith(data, "IIU\0"sv))
    {
        ReadTiff(0, true); // Olympus and Panasonic
    }
    else if (StartsWith(data, "\0MRM"sv))
    {
        // Minolta has put a TIFF file into its own.
        constexpr int64_t kLongestHeader = 64 * 1024;
        constexpr int64_t kNameAndSize = 8;
        if (const auto tiff = Find(m_file, 0, std::min(m_size, kLongestHeader), "\0TTW"sv))
        {
            ReadTiff(*tiff + kNameAndSize, true);
        }
    }
    else if (StartsWith(data, "FUJIFILMCCD-RAW "))
    {
        constexpr int64_t kPlace = 84;
        const std::vector<uint8_t> numbers = ReadBlock(m_file, kPlace, 8);
        HeifBoxReader reader(numbers);
        const auto place = static_cast<int64_t>(reader.Number(4));
        AddPhoto(place, static_cast<int64_t>(reader.Number(4)));
    }
    else if (StartsWith(data.subspan(4), "ftypcrx ") || StartsWith(data, "II\x1a\0\0\0HEAPCCDR"sv))
    {
        try
        {
            data[0] == 'I' ? ReadCanonHeaps() : ReadCanonTracks();
        }
        CATCH_LOG(); // the photo can still be found
    }

    if (!m_negative && !HasGoodPhoto())
    {
        SearchEverywhere();
    }
    std::ranges::stable_sort(m_photos, std::greater(),
                             [](const EmbeddedPhoto& photo) { return int64_t{photo.width} * photo.height; });

    const EmbeddedPhoto best = m_photos.empty() ? EmbeddedPhoto{} : m_photos.front();
    if (m_exif.empty() && !best.exif.empty())
    {
        try
        {
            const TiffFile file(best.exif);
            const TiffDirectory main = file.ReadDirectory(file.FirstDirectory());
            KeepProperties(file, main);
            m_orientation = m_orientation != 0 ? m_orientation : file.ReadWholeNumber(main, kOrientation);
        }
        CATCH_LOG(); // a photo without a date is better than no photo
    }
    // The numbers from 5 on swap width and height. There is nothing to do if the camera has already done that.
    const bool isTurned = m_rawWidth != m_rawHeight && best.width != best.height &&
                          (m_rawWidth > m_rawHeight) != (best.width > best.height);
    if (m_orientation < 1 || m_orientation > 8 || (m_orientation >= 5 && m_rawWidth > 0 && isTurned))
    {
        m_orientation = 1;
    }
}

bool RawPhotoFile::HasGoodPhoto() const noexcept
{
    const int seen = std::max(m_rawWidth, m_rawHeight);
    const int enough = seen > 0 ? std::min(kGoodSize, seen / 2) : kGoodSize; // The first cameras had few pixels.
    return std::ranges::any_of(
        m_photos, [&](const EmbeddedPhoto& photo) { return std::max(photo.width, photo.height) >= enough; });
}

bool RawPhotoFile::MayHaveMore() const noexcept
{
    constexpr double kNearlyAll = 0.9;
    const int seen = std::max(m_rawWidth, m_rawHeight);
    return m_photos.empty() || seen == 0 ||
           std::max(m_photos.front().width, m_photos.front().height) < kNearlyAll * seen;
}

TiffFile RawPhotoFile::OpenTiff(int64_t place)
{
    return TiffFile([file = m_file, place](uint32_t offset, std::span<uint8_t> target) {
        const int size = static_cast<int>(target.size());
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                    avio_seek(file, place + offset, SEEK_SET) < 0 || avio_read(file, target.data(), size) != size);
    });
}

void RawPhotoFile::ReadTiff(int64_t place, bool isKnown)
{
    const TiffFile file = OpenTiff(place);
    std::vector<uint32_t> places{file.FirstDirectory()};
    std::set<uint32_t> known;
    TiffDirectory main;
    std::optional<TiffDirectory> raw;
    bool isEdited = false;
    bool isRaw = isKnown;
    for (size_t i = 0; i < places.size() && known.size() < kMostDirectories; ++i)
    {
        if (places[i] == 0 || !known.insert(places[i]).second)
        {
            continue;
        }
        try
        {
            const TiffDirectory directory = file.ReadDirectory(places[i]);
            const int photometric = file.ReadWholeNumber(directory, kPhotometric);
            const int bits = file.ReadWholeNumber(directory, kBitsPerSample);
            const bool isFromSensor =
                photometric == kColorFilterArray || photometric == kLinearRaw || (bits > 8 && bits < 16);
            // Sony hides the key to the rest in the second one, and Leaf stores everything in the third one.
            isRaw = isRaw || isFromSensor || directory.Find(kDngVersion) || directory.Find(kPrivateData) ||
                    directory.Find(kLeafData);
            if (isFromSensor && file.ReadWholeNumber(directory, kSubfileType) == 0)
            {
                m_rawWidth = file.ReadWholeNumber(directory, kImageWidth);
                m_rawHeight = file.ReadWholeNumber(directory, kImageLength);
                raw = directory;
            }
            isEdited = isEdited || directory.Find(kPreviewProgram);
            const bool hasPhoto = FindInDirectory(file, directory, place);
            // If the first picture is a complete JPEG file, it is the right one, whatever the rest is. This is how the
            // last cameras of Kodak did it.
            isRaw = isRaw || (i == 0 && hasPhoto && !directory.Find(kJpegTables));
            places.push_back(directory.next);
            const std::vector<uint32_t> children = file.ReadWholeNumbers(directory, kSubdirectories);
            places.insert(places.end(), children.begin(),
                          children.begin() + static_cast<ptrdiff_t>(std::min(children.size(), kMostDirectories)));
            if (i == 0)
            {
                main = directory;
            }
        }
        CATCH_LOG(); // the others may be fine
    }
    THROW_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !isRaw);

    m_orientation = file.ReadWholeNumber(main, kOrientation);
    // What a program has to know at least to read the file.
    const std::vector<uint32_t> version = file.ReadWholeNumbers(main, kOldestDngVersion);
    m_isTooNewForWindows = version.size() >= 2 && (version[0] > 1 || version[1] > 4);
    KeepProperties(file, main);

    if (!raw || !main.Find(kDngVersion))
    {
        return;
    }
    // Next to 48 megapixels, iPhones only put a photo with 12. They also say how bright every part of it has to be, and
    // with that, ours looks the same. But when a program has been at work, its photo has what the user has changed.
    const bool canBeLarger =
        (raw->Find(kLocalTones) || main.Find(kLocalTones)) && !isEdited &&
        std::ranges::none_of(m_photos, [&](const EmbeddedPhoto& photo) { return photo.width > m_rawWidth / 2; });
    if (!HasGoodPhoto() || canBeLarger)
    {
        try
        {
            m_negative = std::make_unique<Negative>(m_file, file, main, *raw);
            // Nobody has seen the ones without compression. They can have the colours of the sensor.
            std::erase_if(m_photos, [](const EmbeddedPhoto& photo) { return photo.coding == PhotoCoding::Plain; });
        }
        CATCH_LOG(); // a small photo is better than none
    }
}

// Looks for photos where a directory says that there are some, and remembers where the rest is. Returns whether there
// is one that is compressed.
bool RawPhotoFile::FindInDirectory(const TiffFile& file, const TiffDirectory& directory, int64_t base)
{
    bool hasPhoto = false;
    for (const uint16_t tag : {kPanasonicPhoto, kPanasonicSecondPhoto})
    {
        const TiffEntry* entry = directory.Find(tag);
        if (entry && entry->count > entry->field.size())
        {
            hasPhoto = AddPhoto(base + file.PlaceOf(*entry), entry->count) || hasPhoto;
        }
    }
    const int compression = file.ReadWholeNumber(directory, kCompression);
    const int kind = file.ReadWholeNumber(directory, kSubfileType);
    const bool isOther = std::ranges::find(kOtherKinds, kind) != std::end(kOtherKinds);
    const bool isPreview = kind == 1;
    const int width = file.ReadWholeNumber(directory, kImageWidth);
    const int height = file.ReadWholeNumber(directory, kImageLength);
    const bool isPlain =
        compression == kUncompressed && file.ReadWholeNumber(directory, kPhotometric) == kRedGreenBlue &&
        file.ReadWholeNumber(directory, kBitsPerSample) == 8 && file.ReadWholeNumber(directory, kSamplesPerPixel) == 3;
    for (const auto& [placeTag, sizeTag] :
         {std::pair{kJpegOffset, kJpegSize}, std::pair{kStripOffsets, kStripByteCounts},
          std::pair{kTileOffsets, kTileByteCounts}})
    {
        const std::vector<uint32_t> places = file.ReadWholeNumbers(directory, placeTag);
        const std::vector<uint32_t> sizes = file.ReadWholeNumbers(directory, sizeTag);
        if (places.empty() || places.size() != sizes.size())
        {
            continue;
        }
        const int64_t place = base + places.front();
        const int64_t size = sizes.front();
        const bool isWhole = places.size() == 1 && !isOther && width > 0 && height > 0 && size > 0 && place < m_size;
        if (isWhole && compression == kJpegXlCompression && isPreview)
        {
            m_photos.push_back({place, std::min(size, m_size - place), width, height, PhotoCoding::JpegXl});
            hasPhoto = true;
        }
        else if (isWhole && isPlain && size / 3 / width >= height)
        {
            m_photos.push_back({place, std::min(size, m_size - place), width, height, PhotoCoding::Plain});
        }
        else if (places.size() == 1 && !isOther && AddPhoto(place, size))
        {
            hasPhoto = true;
        }
        else if (placeTag != kJpegOffset) // which some cameras count from the wrong place
        {
            Area area{.begin = place, .end = place};
            for (size_t i = 0; i < places.size(); ++i)
            {
                const int64_t begin = base + places[i];
                area.begin = std::min(area.begin, begin);
                area.end = std::max(area.end, begin + sizes[i]);
            }
            m_rawData.push_back(area);
        }
    }
    constexpr int kAdobeRgb = 3;
    m_isAdobeRgb = m_isAdobeRgb || file.ReadWholeNumber(directory, kPreviewColors) == kAdobeRgb;
    return hasPhoto;
}

// Remembers a photo if there is one at a place, and returns whether there is.
bool RawPhotoFile::AddPhoto(int64_t place, int64_t size)
{
    if (place <= 0 || size <= 0 || place >= m_size || m_photos.size() >= kMostPhotos)
    {
        return false;
    }
    auto header = ReadJpegHeader(m_file, place);
    if (!header)
    {
        return false;
    }
    if (std::ranges::find(m_photos, place, &EmbeddedPhoto::place) == m_photos.end())
    {
        m_photos.push_back({.place = place,
                            .size = std::min(size, m_size - place),
                            .width = header->width,
                            .height = header->height,
                            .profile = std::move(header->profile),
                            .exif = std::move(header->exif)});
    }
    return true;
}

// The newest format of Canon is a film with one picture: the first track is the finished photo.
void RawPhotoFile::ReadCanonTracks()
{
    int64_t position = 0;
    while (position < m_size)
    {
        constexpr int64_t kLongestHeader = 16;
        const std::vector<uint8_t> header =
            ReadBlock(m_file, position, std::min<int64_t>(m_size - position, kLongestHeader));
        HeifBoxReader reader(header);
        auto size = static_cast<int64_t>(reader.Number(4));
        const auto name = static_cast<uint32_t>(reader.Number(4));
        size = size == 1 ? static_cast<int64_t>(reader.Number(8)) : size == 0 ? m_size - position : size;
        if (size < 8)
        {
            break;
        }
        if (name == HeifName("moov") && size <= kLargestStructure)
        {
            const std::vector<uint8_t> structure = ReadBlock(m_file, position, std::min(size, m_size - position));
            HeifBoxReader boxes(HeifBoxReader(structure).NextBox().value_or(HeifBox{}).data);
            while (const auto box = boxes.NextBox())
            {
                if (box->name == HeifName("trak"))
                {
                    ReadTrack(box->data);
                    continue;
                }
                if (box->name != HeifName("uuid"))
                {
                    continue;
                }
                // What Canon says about the photo is spread over several small TIFF files.
                HeifBoxReader parts(box->data);
                parts.Bytes(16); // the name of this box
                std::span<const uint8_t> photo;
                std::span<const uint8_t> exif;
                std::span<const uint8_t> gps;
                while (const auto part = parts.NextBox())
                {
                    switch (part->name)
                    {
                    case HeifName("CMT1"):
                        photo = part->data;
                        break;
                    case HeifName("CMT2"):
                        exif = part->data;
                        break;
                    case HeifName("CMT4"):
                        gps = part->data;
                        break;
                    default:
                        break;
                    }
                }
                if (!photo.empty() && !exif.empty())
                {
                    const TiffFile photoFile(photo);
                    const TiffFile exifFile(exif);
                    const TiffFile gpsFile(gps.empty() ? exif : gps);
                    const TiffDirectory main = photoFile.ReadDirectory(photoFile.FirstDirectory());
                    m_orientation = photoFile.ReadWholeNumber(main, kOrientation);
                    KeepProperties(photoFile, main, exifFile, exifFile.ReadDirectory(exifFile.FirstDirectory()),
                                   gpsFile,
                                   gps.empty() ? TiffDirectory{} : gpsFile.ReadDirectory(gpsFile.FirstDirectory()));
                }
            }
        }
        else if (name == HeifName("uuid") && size <= kLargestStructure)
        {
            Search(position, position + size); // a smaller photo
        }
        position += size;
    }
}

void RawPhotoFile::ReadTrack(std::span<const uint8_t> track)
{
    // The boxes with where the pictures are and how long they are, and everything around those.
    std::vector<std::span<const uint8_t>> boxes{track};
    std::optional<int64_t> place;
    std::optional<int64_t> size;
    while (!boxes.empty())
    {
        HeifBoxReader reader(boxes.back());
        boxes.pop_back();
        while (const auto box = reader.NextBox())
        {
            HeifBoxReader content(box->data);
            switch (box->name)
            {
            case HeifName("mdia"):
            case HeifName("minf"):
            case HeifName("stbl"):
                boxes.push_back(box->data);
                break;
            case HeifName("stsz"):
            {
                content.Number(4); // version and flags
                const uint64_t common = content.Number(4);
                const uint64_t count = content.Number(4);
                size = static_cast<int64_t>(common != 0 || count == 0 ? common : content.Number(4));
                break;
            }
            case HeifName("stco"):
            case HeifName("co64"):
                content.Number(4);
                if (content.Number(4) > 0)
                {
                    place = static_cast<int64_t>(content.Number(box->name == HeifName("co64") ? 8 : 4));
                }
                break;
            default:
                break;
            }
        }
    }
    if (place && size && !AddPhoto(*place, *size))
    {
        m_rawData.push_back({*place, *place + *size});
    }
}

// Before that, Canon had files that consist of heaps. A heap has its directory at the end, and there may be others in
// it.
void RawPhotoFile::ReadCanonHeaps()
{
    constexpr uint16_t kPhoto = 0x2007;
    constexpr uint16_t kPicture = 0x1810;
    constexpr uint16_t kTime = 0x180e;
    constexpr uint16_t kCamera = 0x080a;
    constexpr uint16_t kIsHere = 0x4000; // the value is in the directory
    constexpr uint16_t kTypes = 0x3800;
    constexpr uint16_t kHeapTypes[] = {0x2800, 0x3000};
    constexpr int64_t kHeader = 26;
    constexpr int64_t kEntry = 10;
    constexpr size_t kMostHeaps = 32;

    std::vector<TiffValue> photo;
    std::vector<TiffValue> exif;
    std::vector<Area> heaps{{kHeader, m_size}};
    for (size_t i = 0; i < heaps.size() && i < kMostHeaps; ++i)
    {
        const Area heap = heaps[i];
        if (heap.end - heap.begin < 4 || avio_seek(m_file, heap.end - 4, SEEK_SET) < 0)
        {
            continue;
        }
        const int64_t directory = heap.begin + avio_rl32(m_file);
        if (avio_seek(m_file, directory, SEEK_SET) < 0)
        {
            continue;
        }
        const int count = avio_rl16(m_file);
        for (int entry = 0; entry < count; ++entry)
        {
            avio_seek(m_file, directory + 2 + kEntry * entry, SEEK_SET);
            const auto tag = static_cast<uint16_t>(avio_rl16(m_file));
            const int64_t size = avio_rl32(m_file);
            const int64_t place = heap.begin + avio_rl32(m_file);
            if ((tag & kIsHere) != 0 || avio_feof(m_file) || place + size > heap.end)
            {
                continue;
            }
            if (tag == kPhoto)
            {
                AddPhoto(place, size);
            }
            else if (tag == kPicture)
            {
                constexpr int64_t kRotation = 12;
                avio_seek(m_file, place + kRotation, SEEK_SET);
                const unsigned degrees = avio_rl32(m_file);
                m_orientation = degrees == 90 ? 6 : degrees == 180 ? 3 : degrees == 270 ? 8 : 1;
            }
            else if (tag == kTime)
            {
                avio_seek(m_file, place, SEEK_SET);
                const __time64_t seconds = avio_rl32(m_file); // where the camera was
                tm time{};
                char text[20]{};
                if (_gmtime64_s(&time, &seconds) == 0 && strftime(text, sizeof(text), "%Y:%m:%d %H:%M:%S", &time) > 0)
                {
                    photo.push_back(TiffWriter::Text(kDateTime, text));
                    exif.push_back(TiffWriter::Text(kOriginalDateTime, text));
                }
            }
            else if (tag == kCamera && size <= static_cast<int64_t>(kLongestProperty))
            {
                const std::vector<uint8_t> names = ReadBlock(m_file, place, size);
                const auto end = std::ranges::find(names, uint8_t{0});
                photo.push_back(TiffWriter::Text(kMake, std::string(names.begin(), end)));
                if (end != names.end())
                {
                    photo.push_back(TiffWriter::Text(kModel, std::string(end + 1, std::find(end + 1, names.end(), 0))));
                }
            }
            else if (std::ranges::find(kHeapTypes, tag & kTypes) != std::end(kHeapTypes))
            {
                heaps.push_back({place, place + size});
            }
        }
    }
    if (!photo.empty())
    {
        TiffWriter writer(true);
        if (!exif.empty())
        {
            photo.push_back(writer.Link(kExifDirectory, writer.AddDirectory(std::move(exif))));
        }
        m_exif = writer.Finish(writer.AddDirectory(std::move(photo)));
    }
}

// Cameras that hide a photo somewhere have it outside of what comes from the sensor.
void RawPhotoFile::SearchEverywhere()
{
    std::ranges::sort(m_rawData, {}, &Area::begin);
    int64_t begin = 0;
    for (const Area& area : m_rawData)
    {
        if (area.begin > begin)
        {
            Search(begin, std::min(area.begin, m_size));
        }
        begin = std::max(begin, area.end);
    }
    Search(begin, m_size);
}

void RawPhotoFile::Search(int64_t begin, int64_t end)
{
    while (begin < end && m_photos.size() < kMostPhotos && m_tries++ < kMostTries)
    {
        const auto second = Find(m_file, begin, end, 3, FindBeginning);
        if (!second)
        {
            return;
        }
        begin = *second + 2;
        const int64_t place = *second - 1;
        if (const auto header = ReadJpegHeader(m_file, place))
        {
            const auto last = Find(m_file, header->data, end, "\xff\xd9"sv);
            if (last || end == m_size) // or it has been cut off
            {
                begin = last ? *last + 2 : end;
                AddPhoto(place, begin - place);
            }
        }
    }
}

void RawPhotoFile::KeepProperties(const TiffFile& file, const TiffDirectory& photo)
{
    const auto read = [&](uint16_t tag) {
        try
        {
            if (const std::vector<uint32_t> places = file.ReadWholeNumbers(photo, tag); !places.empty())
            {
                return file.ReadDirectory(places.front());
            }
        }
        CATCH_LOG();
        return TiffDirectory{};
    };
    KeepProperties(file, photo, file, read(kExifDirectory), file, read(kGpsDirectory));
}

// Copies what programs show about a photo.
void RawPhotoFile::KeepProperties(const TiffFile& photoFile, const TiffDirectory& photo, const TiffFile& exifFile,
                                  const TiffDirectory& exif, const TiffFile& gpsFile, const TiffDirectory& gps)
{
    TiffWriter writer(photoFile.IsLittleEndian());
    std::vector<TiffValue> links;
    const auto keep = [&](const TiffFile& file, const TiffDirectory& directory, uint16_t link) {
        std::vector<TiffEntry> entries;
        std::ranges::copy_if(directory.entries, std::back_inserter(entries), [](const TiffEntry& entry) {
            // The first is only for the programs of the maker, and the second points to a directory.
            return entry.tag != kMakerNote && entry.tag != kInteroperability && entry.count <= kLongestProperty;
        });
        if (!entries.empty() && file.IsLittleEndian() == photoFile.IsLittleEndian())
        {
            links.push_back(writer.Link(link, writer.AddDirectory(file.ReadValues(entries))));
        }
    };
    if (!exif.entries.empty())
    {
        keep(exifFile, exif, kExifDirectory);
    }
    else
    {
        // Android has it all in one directory, but Windows looks for it in two.
        TiffDirectory shared;
        std::ranges::copy_if(photo.entries, std::back_inserter(shared.entries), IsAboutTheShot, &TiffEntry::tag);
        keep(photoFile, shared, kExifDirectory);
    }
    keep(gpsFile, gps, kGpsDirectory);

    std::vector<TiffEntry> entries;
    for (const uint16_t tag : {kDescription, kMake, kModel, kSoftware, kDateTime, kArtist, kCopyright})
    {
        if (const TiffEntry* entry = photo.Find(tag); entry && entry->count <= kLongestProperty)
        {
            entries.push_back(*entry);
        }
    }
    std::vector<TiffValue> values = photoFile.ReadValues(entries);
    std::ranges::move(links, std::back_inserter(values));
    if (!values.empty())
    {
        // We supply upright pixels. A viewer should not have to consult another directory that describes the sensor.
        if (photo.Find(kOrientation))
        {
            values.push_back(writer.Short(kOrientation, 1));
        }
        m_exif = writer.Finish(writer.AddDirectory(std::move(values)));
    }

    // Cameras know two sets of colours, and Exif only has a number for the ordinary one. In the format of Adobe, there
    // is a property of its own for the photos in the file.
    constexpr int kAdobeRgb = 2;
    constexpr int kOther = 65535;
    const int colors = exifFile.ReadWholeNumber(exif, kColorSpace);
    if (!photo.Find(kDngVersion) && (colors == kAdobeRgb || colors == kOther))
    {
        m_isAdobeRgb = true;
    }
}

} // namespace lc
