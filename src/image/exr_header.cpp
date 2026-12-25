#include "pch.h"

#include "image/exr_header.h"

#include <wincodec.h>

#include <map>

namespace lc
{
namespace
{

class ExrReader
{
public:
    explicit ExrReader(std::span<const uint8_t> data) noexcept : m_data(data) {}

    bool IsAtEnd() const noexcept { return m_data.empty() || m_data.front() == 0; }

    std::span<const uint8_t> Bytes(size_t size)
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size > m_data.size());
        const auto bytes = m_data.first(size);
        m_data = m_data.subspan(size);
        return bytes;
    }

    uint32_t Number()
    {
        uint32_t number = 0;
        memcpy(&number, Bytes(sizeof(number)).data(), sizeof(number));
        return number;
    }

    std::string Text()
    {
        const auto end = std::ranges::find(m_data, uint8_t{0});
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, end == m_data.end());
        const auto text = Bytes(static_cast<size_t>(end - m_data.begin()));
        Bytes(1);
        return {text.begin(), text.end()};
    }

private:
    std::span<const uint8_t> m_data;
};

// The names of the channels of each layer, which are single letters in capitals.
using Layers = std::map<std::string, std::string>;

Layers ReadLayers(ExrReader reader)
{
    Layers layers;
    while (!reader.IsAtEnd())
    {
        const std::string name = reader.Text();
        reader.Bytes(16); // their kind, and how they are sampled
        const size_t dot = name.rfind('.');
        const std::string letter = dot == name.npos ? name : name.substr(dot + 1);
        if (letter.size() == 1)
        {
            const std::string layer = dot == name.npos ? "" : name.substr(0, dot);
            layers[layer] += static_cast<char>(toupper(static_cast<unsigned char>(letter[0])));
        }
    }
    return layers;
}

// How well a layer does as a picture; 0 means not at all.
int Rate(std::string_view layer, std::string_view channels) noexcept
{
    const auto has = [&](std::string_view letters) {
        return std::ranges::all_of(letters, [&](char letter) { return channels.find(letter) != channels.npos; });
    };
    const int colors = has("RGB") ? 6 : has("Y") ? 3 : 0;
    if (colors == 0)
    {
        return 0;
    }
    // Blender calls the finished picture this. Others give it no name at all.
    constexpr std::string_view kFinished = "combined";
    const bool isFinished = layer.size() >= kFinished.size() &&
                            std::ranges::equal(layer.substr(layer.size() - kFinished.size()), kFinished, {},
                                               [](char c) { return tolower(static_cast<unsigned char>(c)); });
    return colors + (layer.empty() ? 2 : isFinished ? 1 : 0);
}

} // namespace

ExrPicture FindExrPicture(std::span<const uint8_t> file)
{
    ExrReader reader(file);
    reader.Number(); // the mark of these files
    constexpr uint32_t kSeveralParts = 0x1000;
    const bool hasSeveralParts = (reader.Number() & kSeveralParts) != 0;

    ExrPicture best;
    int bestRating = 0;
    for (int part = 0; !reader.IsAtEnd(); ++part)
    {
        Layers layers;
        std::optional<std::array<float, 8>> chromaticities;
        while (!reader.IsAtEnd())
        {
            const std::string name = reader.Text();
            const std::string type = reader.Text();
            const auto value = reader.Bytes(reader.Number());
            if (name == "channels" && type == "chlist")
            {
                layers = ReadLayers(ExrReader(value));
            }
            else if (name == "chromaticities" && value.size() == sizeof(*chromaticities))
            {
                memcpy(chromaticities.emplace().data(), value.data(), value.size());
            }
        }
        reader.Bytes(1);
        for (const auto& [layer, channels] : layers)
        {
            const int rating = Rate(layer, channels);
            if (rating > bestRating)
            {
                best = {.part = part, .layer = layer, .chromaticities = chromaticities};
                bestRating = rating;
            }
        }
        if (!hasSeveralParts)
        {
            break;
        }
    }
    return best;
}

} // namespace lc
