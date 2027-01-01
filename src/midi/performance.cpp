#include "pch.h"

#include "midi/performance.h"
#include "common/text.h"
#include "midi/performer.h"
#include "midi/song_screen.h"

#include <bit>

namespace lc
{
namespace
{

using Bytes = std::vector<uint8_t>;

// Writes the elements of a Matroska file. Each has an identifier and a size.
class ElementWriter
{
public:
    Bytes data;

    void Begin(uint32_t id, uint64_t size)
    {
        Number(id, id > 0xffffff ? 4 : id > 0xffff ? 3 : id > 0xff ? 2 : 1);
        // The size begins with as many zeros as there are more bytes, and a one.
        int bytes = 1;
        while (bytes < 8 && size >= (uint64_t{1} << (7 * bytes)) - 1)
        {
            ++bytes;
        }
        Number(uint64_t{1} << (7 * bytes) | size, bytes);
    }

    void Add(uint32_t id, std::span<const uint8_t> content)
    {
        Begin(id, content.size());
        data.insert(data.end(), content.begin(), content.end());
    }
    void Add(uint32_t id, const ElementWriter& content) { Add(id, std::span(content.data)); }
    void AddText(uint32_t id, std::string_view text)
    {
        Add(id, std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
    }
    void AddReal(uint32_t id, double number)
    {
        Begin(id, 8);
        Number(std::bit_cast<uint64_t>(number), 8);
    }
    // All of the same size, so that nothing moves when one of them changes.
    void AddNumber(uint32_t id, int64_t number)
    {
        Begin(id, 8);
        Number(static_cast<uint64_t>(number), 8);
    }

    void Number(uint64_t number, int bytes)
    {
        for (int i = bytes - 1; i >= 0; --i)
        {
            data.push_back(static_cast<uint8_t>(number >> (8 * i)));
        }
    }
};

constexpr int kSoundTrack = 1;
constexpr int kPictureTrack = 2;

// The times in the file are in milliseconds. A block has one packet of sound, or one picture. A cluster has all blocks
// of some time, and is calculated when somebody reads it. With pictures it is shorter, because these are large.
constexpr int64_t kMillisecond = kTicksPerSecond / 1000;
constexpr int64_t kClusterTime = 1000;
constexpr int64_t kClusterTimeWithPictures = 200;
constexpr int64_t kBlockTime = 20;
constexpr size_t kSamplesInBlock = Performer::kRate * kBlockTime / 1000 * Performer::kChannels;
constexpr size_t kSoundSize = kSamplesInBlock * sizeof(int16_t);
constexpr size_t kBlockHeader = 4; // the track, the time and what is special about it

std::string Convert(const std::string& text)
{
    return ToUtf8(ToWide(text.c_str()));
}

class Performance final : public InputStream
{
public:
    Performance(MidiFile piece, std::shared_ptr<const SoundBank> bank, bool withPictures)
        : InputStream(false), m_piece(std::move(piece)), m_screen(withPictures ? SongScreen::Create(m_piece) : nullptr),
          m_clusterTime(m_screen ? kClusterTimeWithPictures : kClusterTime),
          m_blocks((m_piece.duration / kMillisecond + kBlockTime - 1) / kBlockTime),
          m_performer(m_piece, std::move(bank))
    {
        m_places.push_back(0);
        for (int64_t cluster = 0; cluster * m_clusterTime < m_blocks * kBlockTime; ++cluster)
        {
            ElementWriter beginning;
            BeginCluster(beginning, cluster);
            m_places.push_back(m_places.back() + static_cast<int64_t>(beginning.data.size() + SizeOfBlocks(cluster)));
        }
        // The description says how far away the clusters are, and they come after it. Its size is always the same.
        const Bytes description = Describe(static_cast<int64_t>(Describe(0).size()));
        ElementWriter file;
        ElementWriter format;
        format.AddText(0x4282, "matroska");
        format.AddNumber(0x4287, 4); // the version, and the one that is needed to read it
        format.AddNumber(0x4285, 2);
        file.Add(0x1a45dfa3, format);
        file.Begin(0x18538067, description.size() + static_cast<uint64_t>(m_places.back()));
        file.data.insert(file.data.end(), description.begin(), description.end());
        m_header = std::move(file.data);
        for (int64_t& place : m_places)
        {
            place += static_cast<int64_t>(m_header.size());
        }
        Open(m_places.back(), true);
    }

private:
    HRESULT ReadBytes(uint8_t* buffer, ULONG size, ULONG* read) noexcept override
    try
    {
        *read = 0;
        while (*read < size && m_position < m_places.back())
        {
            const auto end = std::ranges::upper_bound(m_places, m_position);
            const bool isHeader = end == m_places.begin();
            const Bytes& data = isHeader ? m_header : ClusterAt(end - m_places.begin() - 1);
            const auto offset = static_cast<size_t>(m_position - (isHeader ? 0 : *(end - 1)));
            const size_t count = std::min<size_t>(size - *read, data.size() - offset);
            memcpy(buffer + *read, data.data() + offset, count);
            *read += static_cast<ULONG>(count);
            m_position += static_cast<int64_t>(count);
        }
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT MoveTo(int64_t position) noexcept override
    {
        m_position = position;
        return S_OK;
    }

    // Everything before the first cluster.
    Bytes Describe(int64_t size) const
    {
        ElementWriter info;
        info.AddNumber(0x2ad7b1, 1'000'000); // the unit of all times, in nanoseconds
        info.AddReal(0x4489, static_cast<double>(m_blocks * kBlockTime));
        info.AddText(0x4d80, "LibreCodec");
        info.AddText(0x5741, "LibreCodec");

        ElementWriter sound;
        sound.AddReal(0xb5, Performer::kRate);
        sound.AddNumber(0x9f, Performer::kChannels);
        sound.AddNumber(0x6264, 8 * sizeof(int16_t));
        ElementWriter track = BeginTrack(kSoundTrack, 2, "A_PCM/INT/LIT");
        track.AddNumber(0x23e383, kBlockTime * 1'000'000);
        track.Add(0xe1, sound);
        ElementWriter tracks;
        if (m_screen)
        {
            tracks.Add(0xae, DescribePictures());
        }
        tracks.Add(0xae, track);

        ElementWriter tags;
        AddTag(tags, "TITLE", m_piece.title);
        AddTag(tags, "ARTIST", m_piece.artist);
        AddTag(tags, "COPYRIGHT", m_piece.copyright);

        ElementWriter index;
        for (size_t cluster = 0; cluster + 1 < m_places.size(); ++cluster)
        {
            const int64_t time = static_cast<int64_t>(cluster) * m_clusterTime;
            AddPlace(index, time, kSoundTrack, size + m_places[cluster]);
            if (m_screen)
            {
                AddPlace(index, time, kPictureTrack, size + m_places[cluster]);
            }
        }

        ElementWriter description;
        description.Add(0x1549a966, info);
        description.Add(0x1654ae6b, tracks);
        description.Add(0x1254c367, tags);
        description.Add(0x1c53bb6b, index);
        return description.data;
    }

    static ElementWriter DescribePictures()
    {
        constexpr int kBt709 = 1;
        ElementWriter color;
        color.AddNumber(0x55b1, kBt709);
        color.AddNumber(0x55b9, 1); // from 16 to 235
        color.AddNumber(0x55ba, kBt709);
        color.AddNumber(0x55bb, kBt709);
        ElementWriter picture;
        picture.AddNumber(0x9a, 2); // not interlaced
        picture.AddNumber(0xb0, SongScreen::kWidth);
        picture.AddNumber(0xba, SongScreen::kHeight);
        picture.AddText(0x2eb524, "NV12");
        picture.Add(0x55b0, color);
        ElementWriter track = BeginTrack(kPictureTrack, 1, "V_UNCOMPRESSED");
        track.AddNumber(0x23e383, 1'000'000'000 / SongScreen::kRate);
        track.Add(0xe0, picture);
        return track;
    }

    static ElementWriter BeginTrack(int number, int kind, std::string_view codec)
    {
        ElementWriter track;
        track.AddNumber(0xd7, number);
        track.AddNumber(0x73c5, number);
        track.AddNumber(0x83, kind);
        track.AddNumber(0x9c, 0); // one packet in every block
        track.AddText(0x86, codec);
        return track;
    }

    static void AddTag(ElementWriter& tags, std::string_view name, const std::string& text)
    {
        const std::string value = Convert(text);
        if (!value.empty())
        {
            ElementWriter content;
            content.AddText(0x45a3, name);
            content.AddText(0x4487, value);
            ElementWriter tag;
            tag.Add(0x63c0, ElementWriter()); // about the whole file
            tag.Add(0x67c8, content);
            tags.Add(0x7373, tag);
        }
    }

    static void AddPlace(ElementWriter& index, int64_t time, int track, int64_t place)
    {
        ElementWriter position;
        position.AddNumber(0xf7, track);
        position.AddNumber(0xf1, place);
        ElementWriter point;
        point.AddNumber(0xb3, time);
        point.Add(0xb7, position);
        index.Add(0xbb, point);
    }

    // The numbers of the first block in a cluster and of the first one behind it, if so many come in a second.
    std::pair<int64_t, int64_t> BlocksOf(int64_t cluster, int64_t rate) const noexcept
    {
        const int64_t begin = cluster * m_clusterTime;
        const int64_t end = std::min(begin + m_clusterTime, m_blocks * kBlockTime);
        return {(begin * rate + 999) / 1000, (end * rate + 999) / 1000};
    }
    std::pair<int64_t, int64_t> SoundsOf(int64_t cluster) const noexcept
    {
        return BlocksOf(cluster, 1000 / kBlockTime);
    }
    std::pair<int64_t, int64_t> PicturesOf(int64_t cluster) const noexcept
    {
        return BlocksOf(cluster, m_screen ? SongScreen::kRate : 0);
    }

    static void BeginBlock(ElementWriter& writer, int track, int64_t time, size_t size)
    {
        constexpr int kIsComplete = 0x80; // nothing before it is needed
        writer.Begin(0xa3, kBlockHeader + size);
        writer.Number(0x80 | static_cast<uint64_t>(track), 1);
        writer.Number(static_cast<uint64_t>(time), 2);
        writer.Number(kIsComplete, 1);
    }

    size_t SizeOfBlocks(int64_t cluster) const
    {
        const auto sizeOf = [](std::pair<int64_t, int64_t> blocks, size_t size) {
            ElementWriter beginning;
            BeginBlock(beginning, 1, 0, size);
            return static_cast<size_t>(blocks.second - blocks.first) * (beginning.data.size() + size);
        };
        return sizeOf(SoundsOf(cluster), kSoundSize) + sizeOf(PicturesOf(cluster), SongScreen::kSize);
    }

    void BeginCluster(ElementWriter& writer, int64_t cluster) const
    {
        ElementWriter time;
        time.AddNumber(0xe7, cluster * m_clusterTime);
        writer.Begin(0x1f43b675, time.data.size() + SizeOfBlocks(cluster));
        writer.data.insert(writer.data.end(), time.data.begin(), time.data.end());
    }

    const Bytes& ClusterAt(int64_t cluster)
    {
        if (m_clusterNumber == cluster)
        {
            return m_cluster;
        }
        m_clusterNumber = -1;
        ElementWriter writer{.data = std::move(m_cluster)};
        writer.data.clear();
        const auto index = static_cast<size_t>(cluster);
        writer.data.reserve(static_cast<size_t>(m_places[index + 1] - m_places[index]));
        BeginCluster(writer, cluster);
        AddSounds(writer, cluster);
        AddPictures(writer, cluster);
        m_cluster = std::move(writer.data);
        m_clusterNumber = cluster;
        return m_cluster;
    }

    void AddSounds(ElementWriter& writer, int64_t cluster)
    {
        const auto [first, last] = SoundsOf(cluster);
        m_samples.resize(static_cast<size_t>(last - first) * kSamplesInBlock);
        m_performer.Play(cluster * m_clusterTime * Performer::kRate / 1000, m_samples);
        std::span<const int16_t> samples = m_samples;
        for (int64_t block = first; block < last; ++block)
        {
            const auto* sound = reinterpret_cast<const uint8_t*>(samples.data());
            BeginBlock(writer, kSoundTrack, block * kBlockTime - cluster * m_clusterTime, kSoundSize);
            writer.data.insert(writer.data.end(), sound, sound + kSoundSize);
            samples = samples.subspan(kSamplesInBlock);
        }
    }

    void AddPictures(ElementWriter& writer, int64_t cluster)
    {
        const auto [first, last] = PicturesOf(cluster);
        for (int64_t block = first; block < last; ++block)
        {
            const int64_t time = (block * 1000 + SongScreen::kRate / 2) / SongScreen::kRate;
            BeginBlock(writer, kPictureTrack, time - cluster * m_clusterTime, SongScreen::kSize);
            const size_t begin = writer.data.size();
            writer.data.resize(begin + SongScreen::kSize);
            m_screen->Draw(time * kMillisecond, std::span(writer.data).subspan(begin));
        }
    }

    const MidiFile m_piece;
    const std::unique_ptr<SongScreen> m_screen; // if there are words
    const int64_t m_clusterTime;
    const int64_t m_blocks; // of the sound
    Performer m_performer;
    Bytes m_header;
    std::vector<int64_t> m_places; // where the clusters begin, and where the last one ends
    int64_t m_position = 0;
    Bytes m_cluster; // the last one that was read
    int64_t m_clusterNumber = -1;
    std::vector<int16_t> m_samples;
};

} // namespace

std::unique_ptr<InputStream> PerformNotes(std::unique_ptr<InputStream> file, bool withPictures)
{
    constexpr int64_t kLargest = 8 * 1024 * 1024; // some people make larger ones for fun, with millions of notes
    if (!file->IsSeekable() || avio_size(file->Context()) < static_cast<int64_t>(kMidiBeginning))
    {
        return file;
    }
    const PlaceKeeper keeper(file->Context());
    const PacketPtr beginning = ReadBeginning(*file, kMidiBeginning);
    if (!IsMidi({beginning->data, static_cast<size_t>(beginning->size)}))
    {
        return file;
    }
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), avio_size(file->Context()) > kLargest);
    const PacketPtr content = ReadWhole(*file);
    std::shared_ptr<const SoundBank> bank = SoundBank::OfWindows();
    THROW_HR_IF_MSG(MF_E_UNSUPPORTED_BYTESTREAM_TYPE, !bank, "there are no instruments");
    return std::make_unique<Performance>(ReadMidi({content->data, static_cast<size_t>(content->size)}), std::move(bank),
                                         withPictures);
}

bool IsPerformance(const InputStream& stream) noexcept
{
    return dynamic_cast<const Performance*>(&stream) != nullptr;
}

} // namespace lc
