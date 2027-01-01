#include "pch.h"

#include "image/djvu_reader.h"
#include "image/djvu_layers.h"
#include "image/open_picture.h"
#include "office/bytes.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr std::string_view kBeginning = "AT&TFORM";

uint32_t LengthAt(Bytes data, size_t place)
{
    return _byteswap_ulong(At<uint32_t>(data, place));
}

int NumberAt(Bytes data, size_t place)
{
    return _byteswap_ushort(At<uint16_t>(data, place));
}

// Everything in these files is in pieces with a name of four letters.
struct Piece
{
    std::string_view name;
    Bytes content;
};

std::vector<Piece> SplitPage(Bytes page)
{
    std::vector<Piece> pieces;
    for (size_t place = 4; place + 8 <= page.size();)
    {
        const size_t length = std::min<size_t>(LengthAt(page, place + 4), page.size() - place - 8);
        pieces.push_back({{reinterpret_cast<const char*>(&page[place]), 4}, page.subspan(place + 8, length)});
        place += 8 + length + (length & 1);
    }
    return pieces;
}

// --- The file -------------------------------------------------------------------------------------------------------

// A page with everything that it takes from others
struct Page
{
    std::vector<uint8_t> file;
    std::vector<std::vector<uint8_t>> others;
};

class DjvuFile
{
public:
    explicit DjvuFile(AVIOContext* file) : m_file(file) {}

    Page ReadFirstPage()
    {
        const std::vector<uint8_t> head = ReadPart(m_file, 0, 16);
        Require(head.size() == 16 && std::string_view(reinterpret_cast<const char*>(head.data()), 8) == kBeginning);
        const std::string_view kind(reinterpret_cast<const char*>(&head[12]), 4);
        constexpr int64_t kFirst = 12;
        if (kind == "DJVU"sv)
        {
            Page page{.file = ReadPart(m_file, kFirst, LengthAt(head, 8))};
            AddOthers(page, page.file, 0);
            return page;
        }
        Require(kind == "DJVM"sv);
        const int64_t end = kFirst + LengthAt(head, 8);
        for (int64_t place = kFirst + 4; place + kHead <= end;)
        {
            const std::vector<uint8_t> next = ReadPart(m_file, place, kHead + 4);
            Require(next.size() == kHead + 4);
            const std::string_view name(reinterpret_cast<const char*>(next.data()), next.size());
            const uint32_t length = LengthAt(next, 4);
            if (name.starts_with("DIRM"))
            {
                ReadNames(ReadPart(m_file, place + kHead, length));
            }
            else if (name.starts_with("FORM") && name.ends_with("DJVU"))
            {
                Page page{.file = ReadPart(m_file, place + kHead, length)};
                AddOthers(page, page.file, 0);
                return page;
            }
            place += kHead + int64_t{length} + (length & 1);
        }
        THROW_HR(WINCODEC_ERR_FRAMEMISSING); // They are in files of their own.
    }

private:
    static constexpr int64_t kHead = 8;

    // The list at the beginning says where everything is, and how others call it.
    void ReadNames(const std::vector<uint8_t>& list)
    {
        constexpr uint8_t kIsTogether = 0x80;
        const size_t count = static_cast<size_t>(NumberAt(list, 1));
        if ((At<uint8_t>(list, 0) & kIsTogether) == 0)
        {
            return;
        }
        const size_t places = 3;
        const size_t end = places + 4 * count;
        Require(end <= list.size());
        const std::vector<uint8_t> text = UnpackDjvuText(std::span(list).subspan(end));
        size_t place = 4 * count; // behind their lengths and kinds
        for (size_t i = 0; i < count && place < text.size(); ++i)
        {
            constexpr uint8_t kHasName = 0x80;
            constexpr uint8_t kHasTitle = 0x40;
            const uint8_t kind = text[3 * count + i];
            const auto readName = [&] {
                const auto begin = text.begin() + static_cast<ptrdiff_t>(std::min(place, text.size()));
                const auto stop = std::find(begin, text.end(), uint8_t{0});
                place = static_cast<size_t>(stop - text.begin()) + 1;
                return std::string(begin, stop);
            };
            m_places[readName()] = LengthAt(list, places + 4 * i);
            for (const uint8_t bit : {kHasName, kHasTitle})
            {
                if ((kind & bit) != 0)
                {
                    readName();
                }
            }
        }
    }

    // Those that a page names, and those that they name themselves
    void AddOthers(Page& page, Bytes from, int depth) const
    {
        constexpr int kDeepest = 5;
        constexpr size_t kMost = 50;
        for (const Piece& piece : SplitPage(from))
        {
            const auto found = piece.name == "INCL"sv
                                   ? m_places.find(std::string(reinterpret_cast<const char*>(piece.content.data()),
                                                               piece.content.size()))
                                   : m_places.end();
            if (found == m_places.end() || depth >= kDeepest || page.others.size() >= kMost)
            {
                continue;
            }
            const std::vector<uint8_t> head = ReadPart(m_file, found->second, kHead);
            if (head.size() == kHead)
            {
                std::vector<uint8_t> other = ReadPart(m_file, found->second + kHead, LengthAt(head, 4));
                AddOthers(page, other, depth + 1);
                page.others.push_back(std::move(other)); // behind those that it needs itself
            }
        }
    }

    AVIOContext* m_file;
    std::map<std::string, uint32_t> m_places;
};

// --- The page -------------------------------------------------------------------------------------------------------

// Red, green and blue
using Color = std::array<uint8_t, 3>;

// Which colour every piece of ink has. Empty if there is another picture with the colours, or all ink is black.
std::vector<Color> ReadColors(Bytes piece)
{
    constexpr uint8_t kIsForEvery = 0x80;
    constexpr size_t kHead = 3;
    const auto count = static_cast<size_t>(NumberAt(piece, 1));
    const size_t end = kHead + 3 * count;
    Require(end <= piece.size());
    const auto colorAt = [&](size_t index) {
        const Bytes color = piece.subspan(kHead + 3 * index, 3);
        return Color{color[2], color[1], color[0]};
    };
    std::vector<Color> colors;
    if ((piece[0] & kIsForEvery) == 0)
    {
        for (size_t i = 0; i < count; ++i)
        {
            colors.push_back(colorAt(i));
        }
        return colors;
    }
    Require(end + 3 <= piece.size());
    const std::vector<uint8_t> numbers = UnpackDjvuText(piece.subspan(end + 3));
    for (size_t i = 0; i + 2 <= numbers.size(); i += 2)
    {
        const auto index = static_cast<size_t>(NumberAt(numbers, i));
        colors.push_back(index < count ? colorAt(index) : Color());
    }
    return colors;
}

// Any photo with less or more pixels than the page, where it has to be shown
Picture Fit(const Picture& photo, int width, int height)
{
    Picture result{.width = width, .height = height};
    result.pixels.resize(size_t{4} * static_cast<size_t>(width) * static_cast<size_t>(height), 255);
    // Every pixel is the average of what is below it, or lies between its neighbours if that is less than one.
    struct Share
    {
        int first = 0;
        std::vector<float> weights;
    };
    const auto makeShares = [](int from, int to) {
        std::vector<Share> shares(static_cast<size_t>(to));
        const float scale = static_cast<float>(from) / static_cast<float>(to);
        const float reach = std::max(scale, 1.0f);
        for (int i = 0; i < to; ++i)
        {
            const float middle = (static_cast<float>(i) + 0.5f) * scale - 0.5f;
            Share& share = shares[static_cast<size_t>(i)];
            const int first = static_cast<int>(std::ceil(middle - reach));
            const int last = static_cast<int>(std::floor(middle + reach));
            share.first = std::clamp(first, 0, from - 1);
            float sum = 0;
            for (int place = share.first; place <= std::clamp(last, 0, from - 1); ++place)
            {
                const float weight = std::max(1 - std::abs(static_cast<float>(place) - middle) / reach, 0.001f);
                share.weights.push_back(weight);
                sum += weight;
            }
            std::ranges::for_each(share.weights, [&](float& weight) { weight /= sum; });
        }
        return shares;
    };
    const std::vector<Share> columns = makeShares(photo.width, width);
    const std::vector<Share> rows = makeShares(photo.height, height);
    std::vector<float> narrow(size_t{3} * static_cast<size_t>(width) * static_cast<size_t>(photo.height));
    WorkOnRows(photo.height, [&](int first, int last) {
        for (int y = first; y < last; ++y)
        {
            const uint8_t* const row = &photo.pixels[size_t{4} * static_cast<size_t>(photo.width) * y];
            float* value = &narrow[size_t{3} * static_cast<size_t>(width) * y];
            for (const Share& share : columns)
            {
                for (int channel = 0; channel < 3; ++channel, ++value)
                {
                    const uint8_t* source = row + 4 * share.first + channel;
                    for (const float weight : share.weights)
                    {
                        *value += weight * *source;
                        source += 4;
                    }
                }
            }
        }
    });
    WorkOnRows(height, [&](int first, int last) {
        const size_t stride = size_t{3} * static_cast<size_t>(width);
        std::vector<float> sums(stride);
        for (int y = first; y < last; ++y)
        {
            std::ranges::fill(sums, 0.0f);
            const Share& share = rows[static_cast<size_t>(y)];
            const float* source = &narrow[stride * share.first];
            for (const float weight : share.weights)
            {
                for (size_t i = 0; i < stride; ++i)
                {
                    sums[i] += weight * source[i];
                }
                source += stride;
            }
            uint8_t* const row = &result.pixels[size_t{4} * static_cast<size_t>(width) * y];
            for (size_t x = 0; x < static_cast<size_t>(width); ++x)
            {
                for (size_t channel = 0; channel < 3; ++channel)
                {
                    row[4 * x + channel] = static_cast<uint8_t>(sums[3 * x + channel] + 0.5f);
                }
            }
        }
    });
    return result;
}

class DjvuReader final : public PictureReader
{
public:
    explicit DjvuReader(Page page) : m_page(std::move(page))
    {
        for (const std::vector<uint8_t>& other : m_page.others)
        {
            std::ranges::copy(SplitPage(other), std::back_inserter(m_common));
        }
        m_pieces = SplitPage(m_page.file);
        const Bytes about = FindFirst("INFO");
        m_pageWidth = NumberAt(about, 0);
        m_pageHeight = NumberAt(about, 2);
        Require(m_pageWidth > 0 && m_pageHeight > 0);
        const int turn = AtOrZero<uint8_t>(about, 9) & 7;
        m_orientation = turn == 6   ? Orientation{.xx = 0, .xy = 1, .yx = -1, .yy = 0}
                        : turn == 2 ? Orientation{.xx = -1, .xy = 0, .yx = 0, .yy = -1}
                        : turn == 5 ? Orientation{.xx = 0, .xy = -1, .yx = 1, .yy = 0}
                                    : Orientation();
        const float scale = std::min(1.0f, kLongestSide / static_cast<float>(std::max(m_pageWidth, m_pageHeight)));
        m_width = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_pageWidth) * scale)));
        m_height = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_pageHeight) * scale)));
    }

    int Width() const noexcept override { return m_orientation.SwapsSides() ? m_height : m_width; }
    int Height() const noexcept override { return m_orientation.SwapsSides() ? m_width : m_height; }
    bool HasAlpha() const noexcept override { return false; }

    Picture Decode(int maxSize = 0) override
    {
        const int longest = std::max(m_width, m_height);
        const float scale =
            maxSize > 0 && maxSize < longest ? static_cast<float>(maxSize) / static_cast<float>(longest) : 1.0f;
        const int width = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_width) * scale)));
        const int height = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_height) * scale)));
        std::optional<Picture> below = ReadPhoto("BG44", "BGjp", width, height);
        const bool isEmpty = !below;
        if (isEmpty)
        {
            below = Picture{.width = width, .height = height};
            below->pixels.assign(size_t{4} * static_cast<size_t>(width) * static_cast<size_t>(height), 255);
        }
        const bool hasInk = AddInk(*below);
        Require(hasInk || !isEmpty);
        return Turn(std::move(*below), m_orientation);
    }

private:
    static constexpr float kLongestSide = 2048;

    // Nothing if there is none
    Bytes FindFirst(std::string_view name) const noexcept
    {
        for (const std::vector<Piece>* pieces : {&m_pieces, &m_common})
        {
            const auto found = std::ranges::find(*pieces, name, &Piece::name);
            if (found != pieces->end())
            {
                return found->content;
            }
        }
        return {};
    }

    // It is in several pieces, or a usual JPEG file.
    std::optional<Picture> ReadPhoto(std::string_view name, std::string_view jpegName, int width, int height) const
    {
        ScannedPhoto photo;
        for (const Piece& piece : m_pieces)
        {
            if (piece.name == name)
            {
                photo.Add(piece.content);
            }
        }
        if (!photo.IsEmpty())
        {
            return Fit(photo.Finish(width), width, height);
        }
        const Bytes jpeg = FindFirst(jpegName);
        return jpeg.empty() ? std::nullopt : std::optional(Fit(OpenPicture(jpeg)->Decode(), width, height));
    }

    // False if there is none
    bool AddInk(Picture& paper) const
    {
        const Bytes ink = FindFirst("Sjbz");
        if (ink.empty())
        {
            return false;
        }
        InkShapes common;
        for (const std::vector<Piece>* pieces : {&m_common, &m_pieces})
        {
            for (const Piece& piece : *pieces)
            {
                common = piece.name == "Djbz"sv ? ReadCommonShapes(piece.content, common) : std::move(common);
            }
        }
        const Bytes palette = FindFirst("FGbz");
        const std::vector<Color> colors = palette.empty() ? std::vector<Color>() : ReadColors(palette);
        const std::optional<Picture> photo = ReadPhoto("FG44", "FGjp", paper.width, paper.height);

        // How much of every pixel is covered, and with which colours
        const auto width = static_cast<size_t>(paper.width);
        const auto height = static_cast<size_t>(paper.height);
        const auto makePlaces = [](int from, size_t to) {
            std::vector<uint32_t> places(static_cast<size_t>(from));
            for (size_t i = 0; i < places.size(); ++i)
            {
                places[i] = static_cast<uint32_t>(i * to / places.size());
            }
            return places;
        };
        const std::vector<uint32_t> columns = makePlaces(m_pageWidth, width);
        const std::vector<uint32_t> rows = makePlaces(m_pageHeight, height);
        std::vector<uint32_t> counts(width * height);
        std::vector<std::array<uint32_t, 3>> sums(colors.empty() ? 0 : width * height);
        size_t number = 0;
        const auto place = [&](const InkShape& shape, int left, int top) {
            const Color color = number < colors.size() ? colors[number] : Color();
            ++number;
            const int firstRow = std::max(0, -top);
            const int lastRow = std::min(shape.height, m_pageHeight - top);
            const int first = std::max(0, -left);
            const int last = std::min(shape.width, m_pageWidth - left);
            for (int y = firstRow; y < lastRow; ++y)
            {
                const uint8_t* const row = &shape.pixels[static_cast<size_t>(y) * static_cast<size_t>(shape.width)];
                const size_t begin = rows[static_cast<size_t>(top + y)] * width;
                for (int x = first; x < last; ++x)
                {
                    const size_t pixel = begin + columns[static_cast<size_t>(left + x)];
                    counts[pixel] += row[x];
                    if (row[x] != 0 && !sums.empty())
                    {
                        for (size_t channel = 0; channel < 3; ++channel)
                        {
                            sums[pixel][channel] += color[channel];
                        }
                    }
                }
            }
        };
        ReadInk(ink, common, place);

        const auto countEach = [](const std::vector<uint32_t>& places, size_t count) {
            std::vector<uint32_t> result(count);
            std::ranges::for_each(places, [&](uint32_t each) { ++result[each]; });
            return result;
        };
        const std::vector<uint32_t> inColumns = countEach(columns, width);
        const std::vector<uint32_t> inRows = countEach(rows, height);
        for (size_t y = 0; y < height; ++y)
        {
            for (size_t x = 0; x < width; ++x)
            {
                const size_t index = y * width + x;
                const uint32_t count = counts[index];
                if (count == 0)
                {
                    continue;
                }
                const float covered =
                    std::min(1.0f, static_cast<float>(count) / static_cast<float>(inColumns[x] * inRows[y]));
                uint8_t* const pixel = &paper.pixels[4 * index];
                for (size_t channel = 0; channel < 3; ++channel)
                {
                    const float ofInk = !sums.empty()
                                            ? static_cast<float>(sums[index][2 - channel]) / static_cast<float>(count)
                                        : photo ? static_cast<float>(photo->pixels[4 * index + channel])
                                                : 0.0f;
                    const float mixed = static_cast<float>(pixel[channel]) * (1 - covered) + ofInk * covered;
                    pixel[channel] = static_cast<uint8_t>(mixed + 0.5f);
                }
            }
        }
        return true;
    }

    Page m_page;
    std::vector<Piece> m_pieces;
    std::vector<Piece> m_common; // from others
    int m_pageWidth = 0;         // as it was scanned
    int m_pageHeight = 0;
    Orientation m_orientation;
    int m_width = 0; // as it is shown, before it is turned
    int m_height = 0;
};

} // namespace

bool IsDjvu(std::span<const uint8_t> beginning) noexcept
{
    constexpr size_t kKind = 12;
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    return text.starts_with(kBeginning) && text.size() >= kKind + 4 && text.substr(kKind, 3) == "DJV"sv;
}

std::unique_ptr<PictureReader> OpenDjvu(AVIOContext* file)
{
    return std::make_unique<DjvuReader>(DjvuFile(file).ReadFirstPage());
}

} // namespace lc
