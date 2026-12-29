#include "pch.h"

#include "source/structure.h"
#include "source/program_map.h"

#include <chrono>

extern "C"
{
#include <libavutil/intreadwrite.h>
}

namespace lc
{
namespace
{

template <typename T, size_t size>
bool Contains(const T (&all)[size], T wanted) noexcept
{
    return std::ranges::find(all, wanted) != std::end(all);
}

// The first bytes of a file, or all if there are not that many.
std::vector<uint8_t> ReadBeginning(const AVFormatContext& context, int size)
{
    const PlaceKeeper keeper(context.pb);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    const int count = avio_seek(context.pb, 0, SEEK_SET) == 0 ? avio_read(context.pb, data.data(), size) : 0;
    data.resize(static_cast<size_t>(std::max(count, 0)));
    return data;
}

// The sources of Windows for broadcasts and DVDs only look at the first 4 KiB of a file.
constexpr int kSearchedByWindows = 4096;

// An AVI file consists of parts, and each begins with a name and its size. Those with the name LIST or RIFF contain
// others.
struct Part
{
    uint32_t name = 0;
    uint32_t contents = 0; // what is in a list
    int64_t begin = 0;     // of the first part in a list, or what comes after the size
    int64_t end = 0;
};

// Nothing at the end of the file.
std::optional<Part> ReadPart(AVIOContext* file, int64_t place)
{
    if (avio_seek(file, place, SEEK_SET) != place)
    {
        return std::nullopt;
    }
    Part part;
    part.name = avio_rl32(file);
    const int64_t size = avio_rl32(file);
    const bool isList = part.name == MKTAG('L', 'I', 'S', 'T') || part.name == MKTAG('R', 'I', 'F', 'F');
    part.contents = isList ? avio_rl32(file) : 0;
    part.begin = avio_tell(file);
    part.end = place + 8 + size + (size & 1);
    return avio_feof(file) ? std::nullopt : std::optional(part);
}

// The list with the pictures and the sounds.
std::optional<Part> FindFilm(AVIOContext* file)
{
    constexpr int kMostParts = 32;
    int64_t place = 12; // there are the headers
    for (int i = 0; i < kMostParts; ++i)
    {
        const std::optional<Part> part = ReadPart(file, place);
        if (!part || part->contents == MKTAG('m', 'o', 'v', 'i'))
        {
            return part;
        }
        place = part->end;
    }
    return std::nullopt;
}

// The part after another one. Lists in a film only keep things together.
int64_t After(const Part& part) noexcept
{
    return part.contents != 0 ? part.begin : part.end;
}

// The name of a part of a film is the number of its stream and two letters. Those of pictures are dc, db or __, and
// those of sounds wb. Some programs have others for formats of their own, or wrong numbers, and the source of Windows
// does not see these streams.
bool HasHiddenStream(const AVFormatContext& context, const Part& film)
{
    constexpr int kSearched = 64;
    constexpr uint16_t kPictures[] = {'d' | 'c' << 8, 'd' | 'b' << 8, '_' | '_' << 8};
    constexpr uint16_t kSounds[] = {'w' | 'b' << 8};
    constexpr uint16_t kOthers[] = {'p' | 'c' << 8, 't' | 'x' << 8, 'i' | 'x' << 8, 'x' | 'x' << 8}; // colours, ...
    enum class State
    {
        Absent,
        Hidden,
        Seen,
    };
    std::vector<State> states(context.nb_streams);
    int64_t place = film.begin;
    for (int i = 0; i < kSearched; ++i)
    {
        const std::optional<Part> part = ReadPart(context.pb, place);
        if (!part)
        {
            break;
        }
        place = After(*part);
        const int tens = static_cast<int>(part->name & 0xff) - '0';
        const int ones = static_cast<int>(part->name >> 8 & 0xff) - '0';
        const auto letters = static_cast<uint16_t>(part->name >> 16);
        const auto stream = static_cast<size_t>(tens * 10 + ones);
        if (tens < 0 || tens > 9 || ones < 0 || ones > 9 || stream >= states.size() || Contains(kOthers, letters))
        {
            continue;
        }
        const AVMediaType kind = context.streams[stream]->codecpar->codec_type;
        if ((kind == AVMEDIA_TYPE_VIDEO && Contains(kSounds, letters)) ||
            (kind == AVMEDIA_TYPE_AUDIO && Contains(kPictures, letters)))
        {
            return true; // it belongs to another one
        }
        const bool isSeen = kind == AVMEDIA_TYPE_VIDEO ? Contains(kPictures, letters) : Contains(kSounds, letters);
        const bool isPlayed = kind == AVMEDIA_TYPE_VIDEO || kind == AVMEDIA_TYPE_AUDIO;
        states[stream] = isPlayed ? std::max(states[stream], isSeen ? State::Seen : State::Hidden) : State::Absent;
    }
    return std::ranges::find(states, State::Hidden) != states.end();
}

// There may be a list of all parts at the end of an AVI file. Those that can be larger than a gigabyte have several,
// and say in their header where these are.
bool HasIndex(const AVFormatContext& context, const Part& film)
{
    constexpr int kLongestHeader = 1024 * 1024;
    constexpr std::string_view kPlaces = "indx";
    constexpr size_t kCount = 8;
    constexpr size_t kFirst = 28;
    const std::optional<Part> index = ReadPart(context.pb, film.end);
    if (index && index->name == MKTAG('i', 'd', 'x', '1'))
    {
        return true;
    }
    const auto header = ReadBeginning(context, static_cast<int>(std::min<int64_t>(film.begin, kLongestHeader)));
    const std::span<const uint8_t> places(std::ranges::search(header, kPlaces).end(), header.end());
    return places.size() >= kFirst + sizeof(int64_t) && AV_RL32(places.data() + kCount) > 0 &&
           static_cast<int64_t>(AV_RL64(places.data() + kFirst)) < avio_size(context.pb);
}

// If somebody has not finished an AVI file, or has only got the beginning of it, there is no index. Then Windows goes
// from one part to the next, up to the first place that is damaged. For it, the film ends there.
bool IsBroken(const AVFormatContext& context, const Part& film)
{
    constexpr auto kPatience = std::chrono::milliseconds(500);
    constexpr int64_t kWorthwhile = 64 * 1024; // what comes after the damage
    if (HasIndex(context, film))
    {
        return false;
    }
    const auto isName = [](uint32_t name) {
        const std::array<char, 4> letters = std::bit_cast<std::array<char, 4>>(name);
        return std::ranges::all_of(letters, [](char letter) { return letter >= ' ' && letter <= '~'; });
    };
    const int64_t size = avio_size(context.pb);
    const auto start = std::chrono::steady_clock::now();
    int64_t place = film.begin;
    while (std::chrono::steady_clock::now() - start < kPatience)
    {
        const std::optional<Part> part = ReadPart(context.pb, place);
        if (!part || part->name == 0) // some programs reserve more than they need
        {
            return false;
        }
        if (!isName(part->name))
        {
            return size - place > kWorthwhile;
        }
        place = After(*part);
    }
    return false;
}

// The source of Windows for AVI files says that the colours of a picture have changed, but not to what.
bool HasChangingColors(const AVFormatContext& context)
{
    constexpr int kSearched = 8 * 1024;
    constexpr std::string_view kStream = "strh";
    constexpr std::string_view kVideo = "vids";
    constexpr size_t kType = 8;
    constexpr size_t kFlags = 16;
    constexpr uint8_t kPaletteChanges = 1; // in the third byte of the flags
    const std::vector<uint8_t> header = ReadBeginning(context, kSearched);
    for (auto stream = std::ranges::search(header, kStream).begin(); header.end() - stream > kFlags + 4;
         stream = std::ranges::search(stream + 1, header.end(), kStream.begin(), kStream.end()).begin())
    {
        if (std::ranges::equal(std::span(stream + kType, kVideo.size()), kVideo) &&
            (stream[kFlags + 2] & kPaletteChanges) != 0)
        {
            return true;
        }
    }
    return false;
}

// A DVD may begin with a table of its streams. The source of Windows believes it, and is silent when the sound is
// called private data there.
bool HidesSound(std::span<const uint8_t> beginning) noexcept
{
    constexpr std::array<uint8_t, 4> kTable{0, 0, 1, 0xbc};
    constexpr uint8_t kPrivateData = 0x06;
    constexpr uint8_t kSoundOfDvds = 0xbd;
    constexpr size_t kHeaderSize = 8; // its size, two bytes, what is said about all streams, and the size of the rest
    constexpr size_t kEntrySize = 4;
    const std::span<const uint8_t> table(std::ranges::search(beginning, kTable).end(), beginning.end());
    if (table.size() < kHeaderSize)
    {
        return false;
    }
    const auto number = [&](size_t i) { return size_t{table[i]} << 8 | table[i + 1]; };
    const size_t end = std::min(table.size(), number(0) + 2);
    for (size_t i = kHeaderSize + number(4); i + kEntrySize <= end; i += kEntrySize + number(i + 2))
    {
        if (table[i] == kPrivateData && table[i + 1] == kSoundOfDvds)
        {
            return true;
        }
    }
    return false;
}

// Up to eight sounds of a DVD are in the same stream: one for each language, or the same for different amplifiers. The
// source of Windows only shows one of them. If they are of different kinds, it takes one for another, and what there is
// to hear is nothing but noise.
bool HasSeveralSounds(std::span<const uint8_t> beginning) noexcept
{
    constexpr std::array<uint8_t, 4> kPrivateData{0, 0, 1, 0xbd};
    constexpr size_t kHeaderSize = 9; // and then its last byte says how much more there is
    constexpr size_t kNeeded = 4;     // of the content: its number, how many frames begin in it, and where
    constexpr int kMostFrames = 32;
    constexpr int kLargestPacket = 2048;
    std::map<uint8_t, int> packets;
    for (auto found = std::ranges::search(beginning, kPrivateData); !found.empty();
         found = std::ranges::search(found.end(), beginning.end(), kPrivateData.begin(), kPrivateData.end()))
    {
        const std::span<const uint8_t> packet(found.begin(), beginning.end());
        if (packet.size() < kHeaderSize || packet.size() < kHeaderSize + packet[kHeaderSize - 1] + kNeeded)
        {
            break;
        }
        const auto content = packet.subspan(kHeaderSize + packet[kHeaderSize - 1]);
        const uint8_t number = content[0];
        const bool isSound = (number >= 0x80 && number < 0x90) || (number >= 0xa0 && number < 0xa8);
        if (isSound && content[1] < kMostFrames && (content[2] << 8 | content[3]) < kLargestPacket)
        {
            ++packets[number];
        }
    }
    return std::ranges::count_if(packets, [](const auto& each) { return each.second > 1; }) > 1;
}

// The boxes of an MP4 or QuickTime file begin with their size and a name. This looks at those that describe a track.
//
// It may have several kinds of frames, and some films begin with a photo. The source of Windows leaves the whole track
// out, and FFmpeg only the photo. The pictures for the chapters of a podcast are all photos, and no film. For those
// with 256 colours, every kind has its own, and Windows only tells the first.
//
// A track also has a volume, which is 1 for sound. If it is a little less, as in old files, Windows takes it for zero.
bool HasUnusualTrack(const AVFormatContext& context)
{
    constexpr int kFull = 0x100;
    constexpr int64_t kVolume = 44;
    constexpr int64_t kMoreForLongTimes = 12;
    constexpr uint32_t kWithOthers[] = {MKTAG('m', 'o', 'o', 'v'), MKTAG('t', 'r', 'a', 'k'), MKTAG('m', 'd', 'i', 'a'),
                                        MKTAG('m', 'i', 'n', 'f'), MKTAG('s', 't', 'b', 'l')};
    constexpr uint32_t kPhotos[] = {MKTAG('j', 'p', 'e', 'g'), MKTAG('p', 'n', 'g', ' ')};
    constexpr uint32_t kWithColors[] = {MKTAG('r', 'l', 'e', ' '), MKTAG('s', 'm', 'c', ' '), MKTAG('c', 'v', 'i', 'd'),
                                        MKTAG('8', 'B', 'P', 'S')};
    constexpr int kMostBoxes = 1000;
    constexpr uint32_t kMostKinds = 16;
    constexpr int64_t kHeaderSize = 8;
    AVIOContext* file = context.pb;
    const PlaceKeeper keeper(file);
    const int64_t size = avio_size(file);
    bool isQuiet = false;
    int64_t place = 0;
    for (int i = 0; i < kMostBoxes && place + kHeaderSize <= size && avio_seek(file, place, SEEK_SET) == place; ++i)
    {
        int64_t length = avio_rb32(file);
        const uint32_t name = avio_rl32(file);
        if (length == 1)
        {
            length = static_cast<int64_t>(std::min<uint64_t>(avio_rb64(file), INT64_MAX / 2));
        }
        if (length < kHeaderSize)
        {
            break;
        }
        if (Contains(kWithOthers, name))
        {
            place += kHeaderSize;
            continue;
        }
        if (name == MKTAG('t', 'k', 'h', 'd'))
        {
            const bool hasLongTimes = avio_r8(file) == 1;
            avio_seek(file, place + kVolume + (hasLongTimes ? kMoreForLongTimes : 0), SEEK_SET);
            const int volume = static_cast<int>(avio_rb16(file));
            isQuiet = volume > 0 && volume < kFull;
        }
        if (name == MKTAG('s', 'm', 'h', 'd') && isQuiet) // only sound has this one
        {
            return true;
        }
        if (name == MKTAG('s', 't', 's', 'd'))
        {
            avio_skip(file, 4); // its version
            const uint32_t count = std::min(avio_rb32(file), kMostKinds);
            uint32_t photos = 0;
            uint32_t withColors = 0;
            for (uint32_t kind = 0; kind < count; ++kind)
            {
                const int64_t rest = int64_t{avio_rb32(file)} - kHeaderSize;
                const uint32_t format = avio_rl32(file);
                photos += Contains(kPhotos, format) ? 1 : 0;
                withColors += Contains(kWithColors, format) ? 1 : 0;
                avio_skip(file, std::max<int64_t>(rest, 0));
            }
            if ((photos > 0 && photos < count) || withColors > 1)
            {
                return true;
            }
        }
        place += length;
    }
    return false;
}

} // namespace

// The frames of a Matroska file may be compressed once more. The source of Windows only knows two of the four ways, and
// hands the others over as they are, which is nothing but noise. And in old files the name of AAC goes on with its
// kind. Such a stream is left out, and the film is silent.
bool IsUnusualMatroska(const AVFormatContext& context)
{
    constexpr int kSearched = 64 * 1024; // the streams are described at the beginning
    constexpr std::string_view kBzip2 = "\x42\x54\x81\x01";
    constexpr std::string_view kLzo = "\x42\x54\x81\x02";
    constexpr std::string_view kOldAac = "A_AAC/";
    const std::vector<uint8_t> header = ReadBeginning(context, kSearched);
    const std::string_view text(reinterpret_cast<const char*>(header.data()), header.size());
    return std::ranges::any_of(std::array{kBzip2, kLzo, kOldAac},
                               [&](std::string_view sign) { return text.find(sign) != std::string_view::npos; });
}

bool IsUnusualMp4(const AVFormatContext& context)
{
    return HasUnusualTrack(context);
}

bool IsUnusualAvi(const AVFormatContext& context, bool isSlow)
{
    if (HasChangingColors(context))
    {
        return true;
    }
    const PlaceKeeper keeper(context.pb);
    const std::optional<Part> film = FindFilm(context.pb);
    return film && (HasHiddenStream(context, *film) || (!isSlow && IsBroken(context, *film)));
}

// There has to be a pack at the beginning. Video CDs have a lot of nothing in front. And only the packs have a clock:
// if there are no others, Windows does not know how long the film is, or believes that it is over.
bool IsUnusualDvd(const AVFormatContext& context, bool isSlow)
{
    constexpr std::array<uint8_t, 4> kPack{0, 0, 1, 0xba};
    constexpr int kSearched = 1024 * 1024; // about a second
    const std::vector<uint8_t> data = ReadBeginning(context, isSlow ? kSearchedByWindows : kSearched);
    const auto beginning = std::span(data).first(std::min<size_t>(data.size(), kSearchedByWindows));
    const auto first = std::ranges::search(beginning, kPack);
    const auto rest = std::span(data).subspan(static_cast<size_t>(first.end() - beginning.begin()));
    const bool isOnlyPack = data.size() == kSearched && std::ranges::search(rest, kPack).empty();
    return first.empty() || isOnlyPack || HidesSound(beginning) || HasSeveralSounds(data);
}

// Compact discs with DTS or Dolby Digital are for an amplifier that recognizes it. For everybody else they are ordinary
// music, and so are copies of them. The source of Windows plays them literally, which is loud noise. FFmpeg recognizes
// Dolby Digital at once, but reads much more to find DTS.
bool IsUnusualWave(const AVFormatContext& context)
{
    constexpr uint32_t kPcm = 1;
    constexpr int kSearched = 256 * 1024;
    constexpr size_t kLongestFrame = 16 * 1024;
    // The beginning of a frame with 16 or 14 bits in every number, whose halves may have changed places.
    constexpr std::array<uint8_t, 4> kFrames[] = {
        {0x7f, 0xfe, 0x80, 0x01}, {0xfe, 0x7f, 0x01, 0x80}, {0x1f, 0xff, 0xe8, 0x00}, {0xff, 0x1f, 0x00, 0xe8}};
    if (context.nb_streams == 0)
    {
        return false;
    }
    const AVCodecParameters& parameters = *context.streams[0]->codecpar;
    const AVCodecID codec = parameters.codec_id;
    if (codec != AV_CODEC_ID_PCM_S16LE || parameters.codec_tag != kPcm || parameters.ch_layout.nb_channels != 2)
    {
        const bool isSomethingElse = av_get_bits_per_sample(codec) == 0;
        // Windows takes numbers with 64 bits for twice as many with 32.
        return (parameters.codec_tag == kPcm && isSomethingElse) || codec == AV_CODEC_ID_PCM_F64LE;
    }
    const std::vector<uint8_t> data = ReadBeginning(context, kSearched);
    return std::ranges::any_of(kFrames, [&](const std::array<uint8_t, 4>& frame) {
        const auto next = [&](size_t from) {
            const auto rest = std::span(data).subspan(std::min(from, data.size()));
            return static_cast<size_t>(std::ranges::search(rest, frame).begin() - rest.begin()) + from;
        };
        const size_t first = next(0);
        const size_t second = next(first + 1);
        const size_t distance = second - first;
        return distance < kLongestFrame && second + distance + frame.size() <= data.size() &&
               std::ranges::equal(std::span(data).subspan(second + distance, frame.size()), frame);
    });
}

// There have to be ten packets in a row. But what was cut out of a recording may begin anywhere.
bool IsUnusualBroadcast(const AVFormatContext& context)
{
    constexpr size_t kPackets = 10;
    constexpr size_t kLongest = PacketLayout::kSize + 4; // It does not know those with something against damage.
    const std::vector<uint8_t> beginning = ReadBeginning(context, kSearchedByWindows);
    const auto layout = FindPackets(beginning);
    return !layout || layout->distance > kLongest ||
           layout->first + kPackets * layout->distance > static_cast<size_t>(kSearchedByWindows);
}

} // namespace lc
