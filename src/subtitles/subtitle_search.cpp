#include "pch.h"

#include "subtitles/subtitle_search.h"
#include "source/program_map.h"
#include "subtitles/teletext.h"
#include "subtitles/teletext_characters.h"
#include "subtitles/teletext_converter.h"

#include <chrono>

extern "C"
{
#include <libavutil/intreadwrite.h>
}

namespace lc
{
namespace
{

// Calls a function with some pieces of a file and their places. A short one is read completely.
template <typename Function>
void LookAround(AVIOContext* file, int pieces, Function function)
{
    constexpr int kSize = 1024 * 1024; // from a third of a second to three of them
    constexpr int kStride = 7;         // so that the pieces are from everywhere, also when there is no time for all
    constexpr auto kPatience = std::chrono::milliseconds(500);
    const auto start = std::chrono::steady_clock::now();
    const int64_t before = avio_tell(file);
    const int64_t size = avio_size(file);
    const int64_t distance = std::max(size / pieces, int64_t{kSize});
    std::vector<uint8_t> data(kSize);
    for (int i = 0; i < pieces && std::chrono::steady_clock::now() - start < kPatience; ++i)
    {
        const int64_t place = distance * (i * kStride % pieces);
        if (place < size && avio_seek(file, place, SEEK_SET) >= 0)
        {
            const int count = avio_read(file, data.data(), kSize);
            function(std::span<const uint8_t>(data).first(static_cast<size_t>(std::max(count, 0))), place);
        }
    }
    avio_seek(file, before, SEEK_SET);
}

// The pages of a stream that say that they have subtitles. Some of them always show the same, for example that there
// are none at the moment, and others have news.
class PageCollector
{
public:
    void Read(std::span<const uint8_t> data)
    {
        for (const TeletextPage::Packet& packet : TeletextPage::Split(data))
        {
            const std::optional<int> number = TeletextPage::SubtitlesIn(packet);
            if (number && IsForPeople(*number))
            {
                const auto [found, isNew] = m_pages.try_emplace(*number, *number);
                if (!isNew)
                {
                    found->second.Look();
                }
            }
            for (auto& [each, candidate] : m_pages)
            {
                candidate.page.Read(packet);
            }
        }
    }

    // What comes next is from another place in the file.
    void Interrupt()
    {
        for (auto& [number, candidate] : m_pages)
        {
            candidate.Look();
            candidate.page.Clear();
        }
    }

    std::vector<int> PagesWithSubtitles() const
    {
        std::vector<int> numbers;
        for (const auto& [number, candidate] : m_pages)
        {
            if (candidate.hasChanged)
            {
                numbers.push_back(number);
            }
        }
        return numbers;
    }

private:
    struct Candidate
    {
        explicit Candidate(int number) : page(number, 0) {}

        void Look()
        {
            constexpr size_t kMostLines = 4;
            std::vector<TeletextLine> now = page.Lines();
            if (now.empty() || now.size() > kMostLines)
            {
                return;
            }
            hasChanged = hasChanged || (!lines.empty() && lines != now);
            lines = std::move(now);
        }

        TeletextPage page;
        std::vector<TeletextLine> lines;
        bool hasChanged = false;
    };

    // Pages for other purposes have digits beyond 9, so that nobody can choose them.
    static bool IsForPeople(int number) noexcept { return (number & 0xf) <= 9 && (number >> 4 & 0xf) <= 9; }

    std::map<int, Candidate> m_pages;
};

// Puts the data of a stream together, which is spread over the packets of a broadcast.
void ReadStream(std::span<const uint8_t> data, int stream, PageCollector& pages)
{
    constexpr size_t kSize = PacketLayout::kSize;
    constexpr size_t kHeaderSize = 9; // and then its last byte says how much more there is
    const std::optional<PacketLayout> layout = FindPackets(data);
    std::vector<uint8_t> unit;
    const auto finish = [&] {
        if (unit.size() > kHeaderSize && unit.size() > kHeaderSize + unit[kHeaderSize - 1])
        {
            pages.Read(std::span<const uint8_t>(unit).subspan(kHeaderSize + unit[kHeaderSize - 1]));
        }
        unit.clear();
    };
    for (size_t i = layout ? layout->first : data.size(); i + kSize <= data.size(); i += layout->distance)
    {
        const auto packet = data.subspan(i, kSize);
        const bool hasPayload = (packet[3] & 0x10) != 0;
        const bool hasExtraFields = (packet[3] & 0x20) != 0;
        const size_t start = hasExtraFields ? size_t{5} + packet[4] : 4;
        if (StreamOf(packet) != stream || !hasPayload || start >= kSize)
        {
            continue;
        }
        const bool isBeginning = (packet[1] & 0x40) != 0;
        if (isBeginning)
        {
            finish();
        }
        if (isBeginning || !unit.empty())
        {
            unit.insert(unit.end(), packet.begin() + static_cast<ptrdiff_t>(start), packet.end());
        }
    }
    finish();
}

// Broadcasts have something else where these pictures are on a DVD. They begin with their size and the place of their
// instructions, which come at the end. On an HD DVD these numbers are longer, with a zero in front.
bool IsDvdPicture(std::span<const uint8_t> data) noexcept
{
    const uint32_t shortSize = AV_RB16(data.data());
    const uint32_t size = shortSize != 0 ? shortSize : AV_RB32(data.data() + 2);
    const uint32_t instructions = shortSize != 0 ? AV_RB16(data.data() + 2) : AV_RB32(data.data() + 6);
    return instructions >= 4 && instructions < size;
}

} // namespace

std::vector<SubtitleLanguage> SearchTeletext(const AVFormatContext& context, const AVStream& stream)
{
    constexpr int kPieces = 12;
    PageCollector pages;
    LookAround(context.pb, kPieces, [&](std::span<const uint8_t> data, int64_t) {
        ReadStream(data, stream.id, pages);
        pages.Interrupt();
    });

    const AVDictionaryEntry* entry = av_dict_get(stream.metadata, "language", nullptr, 0);
    const std::string_view codes = entry ? entry->value : "";
    const std::string_view language = codes.substr(0, codes.find(','));
    std::vector<SubtitleLanguage> languages;
    for (const int page : pages.PagesWithSubtitles())
    {
        languages.push_back(DescribeTeletext(page, language));
    }
    return languages;
}

std::map<int, int64_t> SearchDvdSubtitles(const AVFormatContext& context)
{
    // Somebody speaks every few seconds, and only then there is something to be found.
    constexpr int kPieces = 32;
    constexpr std::array<uint8_t, 4> kPrivateData{0, 0, 1, 0xbd};
    constexpr size_t kHeaderSize = 9; // and then its last byte says how much more there is
    constexpr size_t kNeeded = 16;    // of the content
    std::map<int, int64_t> places;
    LookAround(context.pb, kPieces, [&](std::span<const uint8_t> data, int64_t place) {
        for (auto found = std::ranges::search(data, kPrivateData); !found.empty();
             found = std::ranges::search(found.end(), data.end(), kPrivateData.begin(), kPrivateData.end()))
        {
            const auto offset = static_cast<size_t>(found.begin() - data.begin());
            const auto packet = data.subspan(offset);
            if (packet.size() < kHeaderSize || packet.size() < kHeaderSize + packet[kHeaderSize - 1] + kNeeded)
            {
                continue;
            }
            const auto content = packet.subspan(kHeaderSize + packet[kHeaderSize - 1]);
            const bool hasTime = (packet[7] & 0x80) != 0;
            const bool hasSubtitles = content[0] >= 0x20 && content[0] < 0x40;
            if (hasTime && hasSubtitles && IsDvdPicture(content.subspan(1)))
            {
                places.try_emplace(content[0], place + static_cast<int64_t>(offset));
            }
        }
    });
    return places;
}

} // namespace lc
