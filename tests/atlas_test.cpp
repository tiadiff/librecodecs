// Maps that consist of borders, roads and places. The tests write small ones, and look at the colours of some places.

#include "pch.h"

#include "image/atlas_file.h"
#include "support/made_files.h"

#include <gtest/gtest.h>

#include <bit>

namespace lctest
{
namespace
{

using namespace std::string_literals;

// A map as a picture. The places are shares of its width and height, from the left and from the top.
class Paper
{
public:
    explicit Paper(const std::string& file)
    {
        const std::span<const uint8_t> data(reinterpret_cast<const uint8_t*>(file.data()), file.size());
        EXPECT_TRUE(lc::IsAtlas(data));
        m_picture = lc::OpenAtlas(data)->Decode(400);
    }

    uint32_t At(double x, double y) const
    {
        const auto column = static_cast<int>(x * (m_picture.width - 1));
        const auto row = static_cast<int>(y * (m_picture.height - 1));
        const uint8_t* const pixel = &m_picture.pixels[size_t{4} * (size_t{1} * row * m_picture.width + column)];
        return static_cast<uint32_t>(pixel[2] << 16 | pixel[1] << 8 | pixel[0]);
    }
    double Ratio() const { return static_cast<double>(m_picture.width) / m_picture.height; }

private:
    lc::Picture m_picture;
};

std::string MakeCollection(const std::vector<std::string>& features)
{
    std::string text = R"({"type": "FeatureCollection", "features": [)";
    for (const std::string& feature : features)
    {
        text += (&feature == &features[0] ? "" : ",") + feature;
    }
    return text + "]}";
}

std::string MakeFeature(const std::string& kind, const std::string& places, const std::string& details = "")
{
    return R"({"type": "Feature", "properties": {)" + details + R"(}, "geometry": {"type": ")" + kind +
           R"(", "coordinates": )" + places + "}}";
}

std::string BigNumber(uint32_t number)
{
    const std::string bytes = Bytes(number);
    return {bytes.rbegin(), bytes.rend()};
}

// The number of the kind is the same everywhere in it.
std::string MakeShapefile(uint32_t kind, const std::vector<std::string>& records)
{
    std::string all;
    for (size_t i = 0; i < records.size(); ++i)
    {
        all += BigNumber(static_cast<uint32_t>(i + 1)) + BigNumber(static_cast<uint32_t>(records[i].size() / 2)) +
               records[i];
    }
    return BigNumber(9994) + std::string(20, '\0') + BigNumber(static_cast<uint32_t>((100 + all.size()) / 2)) +
           Bytes(1000) + Bytes(kind) + std::string(64, '\0') + all;
}

std::string MakeRecord(uint32_t kind, const std::vector<std::vector<std::array<double, 2>>>& lines)
{
    std::string starts;
    std::string places;
    uint32_t count = 0;
    for (const auto& line : lines)
    {
        starts += Bytes(count);
        for (const std::array<double, 2>& place : line)
        {
            places += Bytes(place[0]) + Bytes(place[1]);
            ++count;
        }
    }
    return Bytes(kind) + std::string(32, '\0') + Bytes(static_cast<uint32_t>(lines.size())) + Bytes(count) + starts +
           places;
}

} // namespace

TEST(Atlas, AreasCanHaveHoles)
{
    const std::string red = R"("fill": "#ff0000", "stroke": "#ff0000")";
    const std::string places =
        "[[[10,0],[12,0],[12,2],[10,2],[10,0]],[[10.8,0.8],[11.2,0.8],[11.2,1.2],[10.8,1.2],[10.8,0.8]]]";
    const Paper paper(MakeCollection({MakeFeature("Polygon", places, red)}));
    EXPECT_EQ(paper.At(0.2, 0.5), 0xff0000u);
    EXPECT_NE(paper.At(0.5, 0.5), 0xff0000u);
    EXPECT_NEAR(paper.Ratio(), 1, 0.02);
    // Only one of them, or only a shape
    EXPECT_EQ(Paper(MakeFeature("Polygon", places, red)).At(0.2, 0.5), 0xff0000u);
    EXPECT_NE(Paper(R"({"type": "Polygon", "coordinates": )" + places + "}").At(0.2, 0.5),
              Paper(R"({"type": "Polygon", "coordinates": )" + places + "}").At(0.5, 0.5));
}

TEST(Atlas, NorthIsAtTheTop)
{
    const std::string blue = R"("fill": "#0000ff", "stroke": "#0000ff")";
    const std::string green = R"("fill": "#00ff00", "stroke": "#00ff00")";
    const std::string low = "[[[0,40],[4,40],[4,42],[0,42]]]";
    const std::string high = "[[[[0,42],[4,42],[4,44],[0,44]]]]";
    const Paper paper(MakeCollection({MakeFeature("Polygon", low, blue), MakeFeature("MultiPolygon", high, green)}));
    EXPECT_EQ(paper.At(0.5, 0.25), 0x00ff00u);
    EXPECT_EQ(paper.At(0.5, 0.75), 0x0000ffu);
    EXPECT_LT(paper.Ratio(), 0.8); // Far from the equator, a degree to the east is a shorter way.
    // In metres, everything is as it is.
    const std::string metres = "[[[500000,4600000],[500400,4600000],[500400,4600400],[500000,4600400]]]";
    EXPECT_NEAR(Paper(MakeCollection({MakeFeature("Polygon", metres, blue)})).Ratio(), 1, 0.02);
}

TEST(Atlas, CountriesStayTogetherInThePacific)
{
    const std::string blue = R"("fill": "#0000ff", "stroke": "#0000ff")";
    const std::string east = "[[[176,-10],[180,-10],[180,-4],[176,-4]]]";
    const std::string west = "[[[-180,-10],[-176,-10],[-176,-4],[-180,-4]]]";
    const Paper paper(MakeCollection({MakeFeature("Polygon", east, blue), MakeFeature("Polygon", west, blue)}));
    EXPECT_NEAR(paper.Ratio(), 8 / 6.0, 0.05);
    EXPECT_EQ(paper.At(0.25, 0.5), 0x0000ffu);
    EXPECT_EQ(paper.At(0.75, 0.5), 0x0000ffu);
    // The world is not turned if there is something everywhere.
    const std::string world = "[[[-180,-80],[180,-80],[180,80],[-180,80],[-180,-80]]]";
    EXPECT_NEAR(Paper(MakeCollection({MakeFeature("Polygon", world, blue)})).Ratio(), 360 / 160.0, 0.05);
}

TEST(Atlas, LinesAndPointsAreSeen)
{
    const Paper lines(MakeCollection({MakeFeature("LineString", "[[0,0],[2,0],[2,2]]", R"("stroke": "#ff0000")"),
                                      MakeFeature("MultiLineString", "[[[0,0],[0,2]]]", R"("stroke": "#0000ff")")}));
    EXPECT_NE(lines.At(0.5, 0.5), 0xff0000u);
    bool hasRed = false;
    bool hasBlue = false;
    for (double place = 0; place < 1; place += 0.002)
    {
        hasRed |= lines.At(place, 0.7) == 0xff0000;
        hasBlue |= lines.At(place, 0.7) == 0x0000ff;
    }
    EXPECT_TRUE(hasRed);
    EXPECT_TRUE(hasBlue);
    // A single place is a small dot in the middle.
    const Paper dot(MakeFeature("Point", "[9,45]", R"("marker-color": "#0f0")"));
    EXPECT_EQ(dot.At(0.5, 0.5), 0x00ff00u);
    EXPECT_NE(dot.At(0.2, 0.5), 0x00ff00u);
    EXPECT_ANY_THROW(Paper(MakeFeature("Point", "[0,0]")));
    EXPECT_ANY_THROW(Paper(MakeCollection({})));
}

TEST(Atlas, BordersCanBelongToTwoCountries)
{
    // The one in the middle is only written once, and is used in both directions. All numbers but the first ones say
    // how far it is from the last place.
    const std::string text =
        R"({"type": "Topology", "transform": {"scale": [0.5, 0.5], "translate": [10, 0]}, "objects": {"all": {)"
        R"("type": "GeometryCollection", "geometries": [{"type": "Polygon", "arcs": [[0, 1]]},)"
        R"({"type": "MultiPolygon", "arcs": [[[2, -1]]]}, {"type": "Point", "coordinates": [1, 2]}]}},)"
        R"("arcs": [[[2, 0], [0, 4]], [[2, 4], [-2, 0], [0, -4], [2, 0]], [[2, 0], [2, 0], [0, 4], [-2, 0]]]})";
    const Paper paper(text);
    EXPECT_NEAR(paper.Ratio(), 1, 0.05);
    EXPECT_NE(paper.At(0.2, 0.2), paper.At(0.8, 0.2));
    EXPECT_NE(paper.At(0.8, 0.2), paper.At(0.01, 0.01));
    EXPECT_NE(paper.At(0.25, 0.5), paper.At(0.2, 0.2)); // the dot
}

TEST(Atlas, ShapefilesHaveRecords)
{
    const std::vector<std::vector<std::array<double, 2>>> ring = {
        {{0, 0}, {0, 2}, {2, 2}, {2, 0}, {0, 0}}, {{0.8, 0.8}, {1.2, 0.8}, {1.2, 1.2}, {0.8, 1.2}, {0.8, 0.8}}};
    for (const uint32_t kind : {5u, 15u, 25u})
    {
        const Paper paper(MakeShapefile(kind, {MakeRecord(kind, ring)}));
        EXPECT_NE(paper.At(0.2, 0.5), paper.At(0.5, 0.5)) << kind;
        EXPECT_EQ(paper.At(0.2, 0.5), paper.At(0.8, 0.5)) << kind;
    }
    EXPECT_NEAR(Paper(MakeShapefile(3, {MakeRecord(3, {{{0, 0}, {4, 2}}})})).Ratio(), 2, 0.1);
    const std::string point = Bytes(uint32_t{1}) + Bytes(3.0) + Bytes(4.0);
    const std::string other = Bytes(uint32_t{1}) + Bytes(5.0) + Bytes(4.5);
    EXPECT_GT(Paper(MakeShapefile(1, {point, other})).Ratio(), 1.5);
    // Records can be empty, damaged, or end too early.
    EXPECT_NO_THROW(Paper(MakeShapefile(5, {Bytes(uint32_t{0}), std::string(60, '\xff'), MakeRecord(5, ring)})));
    const std::string file = MakeShapefile(5, {MakeRecord(5, ring)});
    EXPECT_ANY_THROW(Paper(file.substr(0, file.size() - 20)));
}

} // namespace lctest
