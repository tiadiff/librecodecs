#include "pch.h"

#include "image/model_builder.h"
#include "image/simple_models.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>

extern "C"
{
#include <libavutil/intfloat.h>
#include <libavutil/intreadwrite.h>
}
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Color = Model::Color;
using Point = Model::Point;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

// Not a number if it is none
float ToNumber(std::string_view text) noexcept
{
    text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n+"), text.size()));
    float number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() ? number : NAN;
}

uint8_t ToByte(float share) noexcept
{
    return static_cast<uint8_t>((share > 0 ? std::min(share, 1.0f) : 0.0f) * 255 + 0.5f);
}

// --- 3D Studio -----------------------------------------------------------------------------------------------------

// Everything is in pieces with a number and a length, and many of them consist of others.
class StudioFile
{
public:
    explicit StudioFile(std::span<const uint8_t> data) noexcept : m_data(data) {}

    Model Read()
    {
        ReadPieces(0, m_data.size(), 0);
        ModelBuilder builder;
        for (Mesh& mesh : m_meshes)
        {
            // The faces with the same material go together.
            std::map<std::string_view, Surface> parts;
            for (size_t i = 0; i < mesh.surface.corners.size() / 4; ++i)
            {
                Surface& part = parts[i < mesh.materials.size() ? mesh.materials[i] : std::string_view()];
                const auto begin = mesh.surface.corners.begin() + static_cast<ptrdiff_t>(4 * i);
                part.corners.insert(part.corners.end(), begin, begin + 4);
                part.groups.push_back(i < mesh.surface.groups.size() ? mesh.surface.groups[i] : 0);
            }
            for (auto& [name, part] : parts)
            {
                const auto material = m_materials.find(name);
                part.points = mesh.surface.points;
                part.faceColors = {material != m_materials.end() ? material->second.color : Model::kPlastic};
                part.opacity = material != m_materials.end() ? material->second.opacity : 1;
                AddSurface(builder, part);
            }
        }
        return std::move(builder).Finish(Model::Up::Third);
    }

private:
    struct Material
    {
        Color color = Model::kPlastic;
        float opacity = 1;
    };
    struct Mesh
    {
        Surface surface;
        std::vector<std::string_view> materials; // of every face
    };

    float NumberAt(size_t place) const noexcept { return av_int2float(AV_RL32(&m_data[place])); }

    // Moves the place behind it.
    std::string_view TakeText(size_t& place, size_t end) const noexcept
    {
        const std::string_view text = ToText(m_data.subspan(place, end - place));
        const std::string_view name = text.substr(0, text.find('\0'));
        place = std::min(place + name.size() + 1, end);
        return name;
    }

    void ReadPieces(size_t place, size_t end, int depth)
    {
        constexpr int kDeepest = 12;
        constexpr size_t kHeader = 6;
        while (depth < kDeepest && place + kHeader <= end)
        {
            const int kind = AV_RL16(&m_data[place]);
            const size_t length = AV_RL32(&m_data[place + 2]);
            // The last one often is not complete.
            const size_t next = length < kHeader ? end : place + std::min(length, end - place);
            ReadPiece(kind, place + kHeader, next, depth);
            place = next;
        }
    }

    void ReadPiece(int kind, size_t place, size_t end, int depth)
    {
        const size_t length = end - place;
        switch (kind)
        {
        case 0x4d4d: // the file
        case 0x3d3d: // what is in it
            ReadPieces(place, end, depth + 1);
            break;
        case 0x4000: // an object
            TakeText(place, end);
            ReadPieces(place, end, depth + 1);
            break;
        case 0x4100:
            m_meshes.emplace_back();
            ReadPieces(place, end, depth + 1);
            break;
        case 0x4110:
            for (size_t i = length >= 2 && !m_meshes.empty() ? AV_RL16(&m_data[place]) : 0; i > 0; --i)
            {
                if (place + 14 > end)
                {
                    break;
                }
                m_meshes.back().surface.points.push_back(
                    {NumberAt(place + 2), NumberAt(place + 6), NumberAt(place + 10)});
                place += 12;
            }
            break;
        case 0x4120:
            if (length >= 2 && !m_meshes.empty())
            {
                const size_t count = std::min<size_t>(AV_RL16(&m_data[place]), (length - 2) / 8);
                std::vector<uint32_t>& corners = m_meshes.back().surface.corners;
                for (place += 2; corners.size() < 4 * count; place += 8)
                {
                    corners.insert(corners.end(), {AV_RL16(&m_data[place]), AV_RL16(&m_data[place + 2]),
                                                   AV_RL16(&m_data[place + 4]), Surface::kEnd});
                }
                m_meshes.back().materials.resize(count);
                ReadPieces(place, end, depth + 1);
            }
            break;
        case 0x4130: // which faces have a material
            if (!m_meshes.empty())
            {
                const std::string_view name = TakeText(place, end);
                std::vector<std::string_view>& materials = m_meshes.back().materials;
                for (place += 2; place + 2 <= end; place += 2)
                {
                    const size_t face = AV_RL16(&m_data[place]);
                    if (face < materials.size())
                    {
                        materials[face] = name;
                    }
                }
            }
            break;
        case 0x4150: // which faces are round
            for (; place + 4 <= end && !m_meshes.empty(); place += 4)
            {
                m_meshes.back().surface.groups.push_back(AV_RL32(&m_data[place]));
            }
            break;
        case 0xafff:
            m_material = nullptr;
            ReadPieces(place, end, depth + 1);
            break;
        case 0xa000:
            m_material = &m_materials[TakeText(place, end)];
            break;
        case 0xa020: // the colour
        case 0xa050: // how sheer it is
            m_isColor = kind == 0xa020;
            ReadPieces(place, end, depth + 1);
            break;
        case 0x0010:
        case 0x0013:
            if (length >= 12 && m_material && m_isColor)
            {
                m_material->color = {ToByte(NumberAt(place)), ToByte(NumberAt(place + 4)), ToByte(NumberAt(place + 8))};
            }
            break;
        case 0x0011:
        case 0x0012:
            if (length >= 3 && m_material && m_isColor)
            {
                m_material->color = {m_data[place], m_data[place + 1], m_data[place + 2]};
            }
            break;
        case 0x0030:
            if (length >= 2 && m_material && !m_isColor)
            {
                m_material->opacity = 1 - static_cast<float>(AV_RL16(&m_data[place])) / 100;
            }
            break;
        default:
            break;
        }
    }

    const std::span<const uint8_t> m_data;
    std::vector<Mesh> m_meshes;
    std::map<std::string_view, Material> m_materials;
    Material* m_material = nullptr;
    bool m_isColor = false;
};

// --- OFF -----------------------------------------------------------------------------------------------------------

std::string_view WithoutRemarks(std::string_view text) noexcept
{
    while (text.starts_with('#') || text.starts_with('\n') || text.starts_with('\r'))
    {
        text.remove_prefix(std::min(text.find('\n'), text.size() - 1) + 1);
    }
    return text;
}

// The first word says what every point has: a colour (C), a normal (N), a place on a picture (ST), or a fourth number.
bool IsOff(std::string_view text) noexcept
{
    text = WithoutRemarks(text);
    const std::string_view word = text.substr(0, text.find_first_of(" \t\r\n"));
    return word.ends_with("OFF"sv) && word.size() <= 9 && word.find_first_not_of("STCN4nOF"sv) == word.npos;
}

Model ReadOff(std::string_view text)
{
    text = WithoutRemarks(text);
    const std::string_view kind = text.substr(0, text.find_first_of(" \t\r\n"));
    text.remove_prefix(kind.size());
    std::vector<float> numbers;
    // Goes on until a line says something.
    const auto addLine = [&] {
        for (const size_t before = numbers.size(); numbers.size() == before;)
        {
            Require(!text.empty());
            const size_t end = std::min(text.find('\n'), text.size());
            std::string_view line = text.substr(0, end);
            text.remove_prefix(std::min(end + 1, text.size()));
            line = line.substr(0, line.find('#'));
            for (size_t i = line.find_first_not_of(" \t\r"); i < line.size(); i = line.find_first_not_of(" \t\r", i))
            {
                const size_t next = std::min(line.find_first_of(" \t\r", i), line.size());
                numbers.push_back(ToNumber(line.substr(i, next - i)));
                i = next;
            }
        }
    };
    const auto takeLine = [&] {
        numbers.clear();
        addLine();
    };
    takeLine();
    Require(numbers.size() >= 2 && numbers[0] >= 3 && numbers[1] >= 1);
    const float points = numbers[0];
    const float faces = numbers[1];
    const size_t normal = kind.find('N') != kind.npos ? 3 : 0;
    const size_t fourth = kind.find('4') != kind.npos ? 1 : 0;
    const bool hasColors = kind.find('C') != kind.npos;
    const auto toColor = [](std::span<const float> color) {
        // Some have shares, and others have numbers up to 255.
        const bool isShare = std::ranges::all_of(color, [](float channel) { return channel <= 1; });
        const auto channel = [&](size_t i) { return ToByte(isShare ? color[i] : color[i] / 255); };
        return Color{channel(0), channel(1), channel(2)};
    };
    Surface surface;
    std::vector<Color> colors;
    for (float i = 0; i < points; ++i)
    {
        takeLine();
        Require(numbers.size() >= 3);
        surface.points.push_back({numbers[0], numbers[1], numbers[2]});
        const size_t color = 3 + fourth + normal;
        colors.push_back(hasColors && numbers.size() >= color + 3 ? toColor(std::span(numbers).subspan(color, 3))
                                                                  : Model::kPlastic);
    }
    for (float i = 0; i < faces && !text.empty(); ++i)
    {
        takeLine();
        const size_t count = numbers[0] >= 0 && numbers[0] < 1e6f ? static_cast<size_t>(numbers[0]) : 0;
        while (numbers.size() <= count)
        {
            addLine(); // Some programs begin a new one in between.
        }
        const bool hasOwn = numbers.size() >= count + 4;
        for (size_t corner = 1; corner <= count; ++corner)
        {
            const float number = numbers[corner];
            Require(number >= 0 && number < points);
            surface.corners.push_back(static_cast<uint32_t>(number));
            surface.cornerColors.push_back(hasOwn ? toColor(std::span(numbers).subspan(count + 1, 3))
                                                  : colors[static_cast<size_t>(number)]);
        }
        surface.corners.push_back(Surface::kEnd);
        surface.cornerColors.push_back({});
    }
    ModelBuilder builder;
    AddSurface(builder, surface);
    return std::move(builder).Finish(Model::Up::MaybeThird);
}

// --- AMF -----------------------------------------------------------------------------------------------------------

bool IsAmf(std::string_view text) noexcept
{
    return text.find("<amf"sv) != text.npos && text.find_first_not_of("\xef\xbb\xbf \t\r\n"sv) == text.find('<');
}

// Every number has an element of its own. So this does not remember them, but only the last ones.
Model ReadAmf(std::string_view text)
{
    struct Volume
    {
        std::string_view material;
        std::optional<Color> color;
        size_t end = 0; // of its corners
    };
    ModelBuilder builder;
    std::map<std::string_view, Color> materials;
    std::map<char, float> numbers;
    Surface surface;
    std::vector<Volume> volumes;
    std::vector<Surface> objects;
    std::vector<std::vector<Volume>> parts;
    std::optional<Color> color;
    std::string_view material;
    const auto valueOf = [](std::string_view tag, std::string_view name) {
        const size_t place = tag.find(name);
        const size_t begin = place == tag.npos ? tag.npos : tag.find_first_of("\"'", place);
        return begin == tag.npos ? std::string_view()
                                 : tag.substr(begin + 1, tag.find(tag[begin], begin + 1) - begin - 1);
    };
    for (size_t place = text.find('<'); place != text.npos;)
    {
        const size_t end = std::min(text.find('>', place), text.size());
        const std::string_view tag = text.substr(place + 1, end - place - 1);
        const std::string_view name = tag.substr(0, tag.find_first_of(" \t\r\n/", 1));
        const size_t next = text.find('<', end);
        const std::string_view content = end < text.size() ? text.substr(end + 1, next - end - 1) : std::string_view();
        const auto is = [&](std::string_view each) { return name == each; };
        if (name.size() == 1)
        {
            numbers[name[0]] = ToNumber(content);
        }
        else if (is("v1"sv) || is("v2"sv) || is("v3"sv))
        {
            const float number = ToNumber(content);
            surface.corners.push_back(number >= 0 && number < 4e9f
                                          ? static_cast<uint32_t>(std::stoul(std::string(content)))
                                          : Surface::kEnd - 1);
        }
        else if (is("/triangle"sv))
        {
            surface.corners.push_back(Surface::kEnd);
        }
        else if (is("/coordinates"sv))
        {
            surface.points.push_back({numbers['x'], numbers['y'], numbers['z']});
        }
        else if (is("material"sv))
        {
            material = valueOf(tag, "id");
            color.reset();
        }
        else if (is("/color"sv))
        {
            color = Color{ToByte(numbers['r']), ToByte(numbers['g']), ToByte(numbers['b'])};
        }
        else if (is("/material"sv))
        {
            materials[material] = color.value_or(Model::kPlastic);
            color.reset();
        }
        else if (is("volume"sv))
        {
            volumes.push_back({.material = valueOf(tag, "materialid")});
            color.reset();
        }
        else if (is("/volume"sv) && !volumes.empty())
        {
            volumes.back().color = color;
            volumes.back().end = surface.corners.size();
            color.reset();
        }
        else if (is("/object"sv))
        {
            objects.push_back(std::move(surface));
            parts.push_back(std::move(volumes));
            surface = {};
            volumes = {};
        }
        place = next;
    }
    for (size_t i = 0; i < objects.size(); ++i)
    {
        // The materials can be at the end.
        Surface part{.points = std::move(objects[i].points)};
        size_t begin = 0;
        for (const Volume& volume : parts[i])
        {
            const auto found = materials.find(volume.material);
            const Color usual = found != materials.end() ? found->second : Model::kPlastic;
            part.faceColors = {volume.color.value_or(usual)};
            part.corners.assign(objects[i].corners.begin() + static_cast<ptrdiff_t>(begin),
                                objects[i].corners.begin() + static_cast<ptrdiff_t>(std::max(begin, volume.end)));
            begin = std::max(begin, volume.end);
            AddSurface(builder, part);
        }
    }
    return std::move(builder).Finish(Model::Up::Third);
}

// --- MagicaVoxel ---------------------------------------------------------------------------------------------------

// See https://github.com/ephtracy/voxel-model.
class VoxelFile
{
public:
    explicit VoxelFile(std::span<const uint8_t> data) : m_data(data)
    {
        // A cube with brighter and darker colours, if the file has none
        for (size_t i = 0; i < 215; ++i)
        {
            const auto channel = [](size_t step) { return static_cast<uint8_t>(255 - 51 * step); };
            m_colors[i + 1] = {channel(i / 36), channel(i / 6 % 6), channel(i % 6)};
        }
        constexpr std::array<uint8_t, 10> kSteps = {238, 221, 187, 170, 136, 119, 85, 68, 34, 17};
        for (size_t i = 0; i < 40; ++i)
        {
            const uint8_t step = kSteps[i % 10];
            const auto channel = [&](size_t which) { return i / 10 == which || i / 10 == 3 ? step : uint8_t{0}; };
            m_colors[i + 216] = {channel(0), channel(1), channel(2)};
        }
    }

    Model Read()
    {
        constexpr size_t kHeader = 12;
        for (size_t place = 8; place + kHeader <= m_data.size();)
        {
            const std::string_view kind = ToText(m_data.subspan(place, 4));
            const size_t length = std::min<size_t>(AV_RL32(&m_data[place + 4]), m_data.size() - place - kHeader);
            ReadPiece(kind, m_data.subspan(place + kHeader, length));
            place += kHeader + length;
        }
        if (m_nodes.empty())
        {
            // Several models are the pictures of a film.
            Place(0, {});
        }
        else
        {
            Visit(0, {}, 0);
        }
        return std::move(m_builder).Finish(Model::Up::Third);
    }

private:
    // Whole numbers, because everything consists of cubes
    using Spot = std::array<int, 3>;
    struct Turn
    {
        std::array<Spot, 3> rows = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
        Spot move{};

        Spot operator()(const Spot& spot, bool isWay = false) const noexcept
        {
            Spot turned = isWay ? Spot() : move;
            for (size_t row = 0; row < 3; ++row)
            {
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    turned[row] += rows[row][axis] * spot[axis];
                }
            }
            return turned;
        }
        // First the other one
        Turn After(const Turn& other) const noexcept
        {
            Turn both;
            for (size_t row = 0; row < 3; ++row)
            {
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    both.rows[row][axis] = 0;
                    for (size_t i = 0; i < 3; ++i)
                    {
                        both.rows[row][axis] += rows[row][i] * other.rows[i][axis];
                    }
                }
            }
            both.move = (*this)(other.move);
            return both;
        }
    };
    struct Shape
    {
        Spot size{};
        std::span<const uint8_t> cubes; // three places and a colour for each
    };
    struct Node
    {
        std::vector<uint32_t> children;
        std::vector<uint32_t> shapes;
        Turn turn;
        bool isHidden = false;
    };

    // Goes through a piece. Behind its end, everything is 0.
    struct Reader
    {
        std::span<const uint8_t> data;

        uint32_t Number() noexcept
        {
            const uint32_t number = data.size() >= 4 ? AV_RL32(data.data()) : 0;
            data = data.subspan(std::min<size_t>(data.size(), 4));
            return number;
        }
        std::string_view Text() noexcept
        {
            const uint32_t wanted = Number(); // which also moves on
            const size_t length = std::min<size_t>(wanted, data.size());
            const std::string_view text = ToText(data.first(length));
            data = data.subspan(length);
            return text;
        }
        std::map<std::string_view, std::string_view> Pairs()
        {
            std::map<std::string_view, std::string_view> pairs;
            for (uint32_t i = Number(); i > 0 && !data.empty(); --i)
            {
                const std::string_view key = Text();
                pairs[key] = Text();
            }
            return pairs;
        }
    };

    void ReadPiece(std::string_view kind, std::span<const uint8_t> content)
    {
        Reader reader{content};
        if (kind == "SIZE"sv && content.size() >= 12)
        {
            Shape shape;
            std::ranges::generate(shape.size, [&] { return static_cast<int>(std::min(reader.Number(), 256u)); });
            m_shapes.push_back(shape);
        }
        else if (kind == "XYZI"sv && !m_shapes.empty())
        {
            const uint32_t wanted = reader.Number();
            const size_t count = std::min<size_t>(wanted, reader.data.size() / 4);
            m_shapes.back().cubes = reader.data.first(4 * count);
        }
        else if (kind == "RGBA"sv)
        {
            for (size_t i = 0; i < 255 && 4 * i + 4 <= content.size(); ++i)
            {
                m_colors[i + 1] = {content[4 * i], content[4 * i + 1], content[4 * i + 2]};
            }
        }
        else if (kind == "nTRN"sv)
        {
            Node& node = m_nodes[reader.Number()];
            node.isHidden = reader.Pairs()["_hidden"sv] == "1"sv;
            node.children = {reader.Number()};
            reader.Number();
            reader.Number(); // the layer
            if (reader.Number() > 0)
            {
                auto frame = reader.Pairs();
                node.turn = ReadTurn(frame["_r"sv], frame["_t"sv]);
            }
        }
        else if (kind == "nGRP"sv || kind == "nSHP"sv)
        {
            Node& node = m_nodes[reader.Number()];
            reader.Pairs();
            for (uint32_t i = reader.Number(); i > 0 && !reader.data.empty(); --i)
            {
                (kind == "nGRP"sv ? node.children : node.shapes).push_back(reader.Number());
                if (kind == "nSHP"sv)
                {
                    reader.Pairs();
                }
            }
        }
    }

    // Two bits say in which column the first row is not 0, two bits the same for the second one, and three bits are
    // signs.
    static Turn ReadTurn(std::string_view rotation, std::string_view move)
    {
        Turn turn;
        const float bits = ToNumber(rotation);
        if (bits >= 0 && bits < 128)
        {
            const int number = static_cast<int>(bits);
            const size_t first = number & 3;
            const size_t second = number >> 2 & 3;
            if (first < 3 && second < 3 && first != second)
            {
                turn.rows = {};
                turn.rows[0][first] = (number & 16) != 0 ? -1 : 1;
                turn.rows[1][second] = (number & 32) != 0 ? -1 : 1;
                turn.rows[2][3 - first - second] = (number & 64) != 0 ? -1 : 1;
            }
        }
        for (int& place : turn.move)
        {
            const float number = ToNumber(move);
            place = std::abs(number) < 1e6f ? static_cast<int>(number) : 0;
            move.remove_prefix(std::min(move.find_first_not_of(' '), move.size()));
            move.remove_prefix(std::min(move.find(' '), move.size()));
        }
        return turn;
    }

    void Visit(uint32_t number, const Turn& turn, int depth)
    {
        constexpr int kDeepest = 64;
        constexpr int kMostVisits = 100'000;
        const auto node = m_nodes.find(number);
        if (node == m_nodes.end() || node->second.isHidden)
        {
            return;
        }
        Require(depth < kDeepest && ++m_visits < kMostVisits);
        const Turn whole = turn.After(node->second.turn);
        for (const uint32_t shape : node->second.shapes)
        {
            Place(shape, whole);
        }
        for (const uint32_t child : node->second.children)
        {
            Visit(child, whole, depth + 1);
        }
    }

    // Only the sides that no other cube hides
    void Place(size_t number, const Turn& turn)
    {
        if (number >= m_shapes.size())
        {
            return;
        }
        const Shape& shape = m_shapes[number];
        const auto& size = shape.size;
        std::vector<uint8_t> colors(size_t{1} * size[0] * size[1] * size[2]);
        const auto indexOf = [&](const Spot& spot) {
            return size_t{1} * (spot[2] * size[1] + spot[1]) * size[0] + spot[0];
        };
        const auto isIn = [&](const Spot& spot) {
            return spot[0] >= 0 && spot[1] >= 0 && spot[2] >= 0 && spot[0] < size[0] && spot[1] < size[1] &&
                   spot[2] < size[2];
        };
        for (size_t i = 0; i + 4 <= shape.cubes.size(); i += 4)
        {
            const Spot spot = {shape.cubes[i], shape.cubes[i + 1], shape.cubes[i + 2]};
            if (isIn(spot))
            {
                colors[indexOf(spot)] = shape.cubes[i + 3];
            }
        }
        // Twice as large, so that the middle of a cube is a whole number
        const auto toPoint = [&](const Spot& corner) {
            Spot fromMiddle{};
            for (size_t axis = 0; axis < 3; ++axis)
            {
                fromMiddle[axis] = 2 * (corner[axis] - size[axis] / 2);
            }
            const Spot turned = turn(fromMiddle, true);
            Point point{};
            for (size_t axis = 0; axis < 3; ++axis)
            {
                point[axis] = static_cast<float>(turned[axis]) / 2 + static_cast<float>(turn.move[axis]);
            }
            return point;
        };
        for (size_t i = 0; i + 4 <= shape.cubes.size(); i += 4)
        {
            const Spot spot = {shape.cubes[i], shape.cubes[i + 1], shape.cubes[i + 2]};
            if (!isIn(spot))
            {
                continue;
            }
            for (size_t side = 0; side < 6; ++side)
            {
                const size_t axis = side / 2;
                Spot beside = spot;
                beside[axis] += side % 2 == 0 ? 1 : -1;
                if (isIn(beside) && colors[indexOf(beside)] != 0)
                {
                    continue;
                }
                std::array<Spot, 4> corners{spot, spot, spot, spot};
                for (size_t corner = 0; corner < 4; ++corner)
                {
                    corners[corner][axis] += side % 2 == 0 ? 1 : 0;
                    corners[corner][(axis + 1) % 3] += corner == 1 || corner == 2 ? 1 : 0;
                    corners[corner][(axis + 2) % 3] += corner >= 2 ? 1 : 0;
                }
                const Color color = m_colors[shape.cubes[i + 3]];
                const std::array<Point, 4> points = {toPoint(corners[0]), toPoint(corners[1]), toPoint(corners[2]),
                                                     toPoint(corners[3])};
                m_builder.Add({points[0], points[1], points[2]}, color);
                m_builder.Add({points[0], points[2], points[3]}, color);
            }
        }
    }

    const std::span<const uint8_t> m_data;
    std::array<Color, 256> m_colors{};
    std::vector<Shape> m_shapes;
    std::map<uint32_t, Node> m_nodes;
    ModelBuilder m_builder;
    int m_visits = 0;
};

bool IsStudio(std::span<const uint8_t> data) noexcept
{
    return data.size() > 16 && AV_RL16(data.data()) == 0x4d4d && AV_RL32(&data[2]) > 6 &&
           (AV_RL16(&data[6]) == 0x0002 || AV_RL16(&data[6]) == 0x3d3d);
}

} // namespace

bool IsSimpleModel(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text = ToText(beginning);
    return IsStudio(beginning) || text.starts_with("VOX "sv) || IsOff(text) || IsAmf(text);
}

Model ReadSimpleModel(std::span<const uint8_t> file)
{
    const std::string_view text = ToText(file);
    return IsStudio(file)               ? StudioFile(file).Read()
           : text.starts_with("VOX "sv) ? VoxelFile(file).Read()
           : IsOff(text)                ? ReadOff(text)
                                        : ReadAmf(text);
}

} // namespace lc
