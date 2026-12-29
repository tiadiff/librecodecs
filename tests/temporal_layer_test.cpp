// Which pictures of HEVC belong to which temporal layer, and how many layers there are.

#include "pch.h"

#include "codecs/temporal_layer.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

constexpr int kPicture = 1;
constexpr int kKeyFrame = 20;
constexpr int kSequenceParameters = 33;
constexpr int kDelimiter = 35;
constexpr int kMessage = 39;

using Unit = std::vector<uint8_t>;

// The first two bytes of a unit, and one more. A film may have several views.
Unit MakeUnit(int type, int layer, uint8_t content = 0x80, int view = 0)
{
    return {static_cast<uint8_t>(type << 1 | view >> 5), static_cast<uint8_t>((view & 31) << 3 | (layer + 1)), content};
}

// What the headers say when there are so many layers.
Unit Parameters(int layers, int view = 0)
{
    return MakeUnit(kSequenceParameters, 0, static_cast<uint8_t>((layers - 1) << 1 | 1), view);
}

std::vector<uint8_t> WithStartCodes(const std::vector<Unit>& units)
{
    std::vector<uint8_t> packet;
    for (const Unit& unit : units)
    {
        packet.insert(packet.end(), packet.empty() ? 1 : 0, 0); // the first code may be longer
        packet.insert(packet.end(), {0, 0, 1});
        packet.insert(packet.end(), unit.begin(), unit.end());
    }
    return packet;
}

std::vector<uint8_t> WithLengths(const std::vector<Unit>& units, int lengthSize)
{
    std::vector<uint8_t> packet;
    for (const Unit& unit : units)
    {
        packet.insert(packet.end(), lengthSize - 1, 0);
        packet.push_back(static_cast<uint8_t>(unit.size()));
        packet.insert(packet.end(), unit.begin(), unit.end());
    }
    return packet;
}

TEST(TemporalLayer, IsThatOfThePicture)
{
    const std::vector<Unit> withOthers{MakeUnit(kDelimiter, 0), MakeUnit(kMessage, 0), MakeUnit(kPicture, 2),
                                       MakeUnit(kPicture, 2)};
    EXPECT_EQ(lc::ReadTemporalLayers(WithStartCodes({MakeUnit(kKeyFrame, 0)})).ofPicture, 0);
    EXPECT_EQ(lc::ReadTemporalLayers(WithStartCodes(withOthers)).ofPicture, 2);
    for (const int lengthSize : {1, 2, 4})
    {
        EXPECT_EQ(lc::ReadTemporalLayers(WithLengths(withOthers, lengthSize), lengthSize).ofPicture, 2);
    }
    EXPECT_EQ(lc::ReadTemporalLayers(WithStartCodes({MakeUnit(kDelimiter, 0), MakeUnit(kMessage, 0)})).ofPicture, -1);
}

// The headers come in front of a picture, or in a record of their own.
TEST(TemporalLayer, KnowsTheHighestOne)
{
    const std::vector<Unit> units{MakeUnit(kDelimiter, 0), Parameters(3), MakeUnit(kKeyFrame, 0)};
    EXPECT_EQ(lc::ReadTemporalLayers(WithStartCodes(units)).highest, 2);
    EXPECT_EQ(lc::ReadTemporalLayers(WithLengths(units, 4), 4).highest, 2);
    EXPECT_EQ(lc::ReadTemporalLayers(WithStartCodes({MakeUnit(kPicture, 1)})).highest, -1) << "it says nothing";
    // The headers of a second view say something else in the same place.
    const std::vector<Unit> twoViews{Parameters(1), Parameters(8, 1), MakeUnit(kKeyFrame, 0)};
    EXPECT_EQ(lc::ReadTemporalLayers(WithStartCodes(twoViews)).highest, 0);

    EXPECT_EQ(lc::HighestLayerIn(WithStartCodes({Parameters(2)})), 1);
    EXPECT_EQ(lc::HighestLayerIn({}), -1);
    std::vector<uint8_t> record(23, 0);
    record[0] = 1;
    record[21] = 3 << 3 | 0b111; // three layers, lengths of four bytes
    EXPECT_EQ(lc::HighestLayerIn(record), 2);
    record[21] = 0b111;
    EXPECT_EQ(lc::HighestLayerIn(record), -1) << "whoever wrote it did not know";
}

TEST(TemporalLayer, SurvivesDamage)
{
    const std::vector<Unit> units{Parameters(2), MakeUnit(kPicture, 1)};
    for (const int lengthSize : {0, 4})
    {
        const std::vector<uint8_t> whole = lengthSize == 0 ? WithStartCodes(units) : WithLengths(units, lengthSize);
        for (size_t size = 0; size < whole.size() - 1; ++size)
        {
            // A copy of its own, so that nobody reads what follows without being noticed.
            const std::vector<uint8_t> part(whole.begin(), whole.begin() + static_cast<ptrdiff_t>(size));
            const lc::TemporalLayers layers = lc::ReadTemporalLayers(part, lengthSize);
            EXPECT_EQ(layers.ofPicture, -1) << size << " bytes";
            EXPECT_TRUE(layers.highest == -1 || layers.highest == 1) << size << " bytes";
        }
    }
    const std::vector<uint8_t> tooLong{0xff, 0xff, 0xff, 0xff, 2, 1};
    EXPECT_EQ(lc::ReadTemporalLayers(tooLong, 4).ofPicture, 0);
}

TEST(TemporalLayer, KnowsHowUnitsAreSeparated)
{
    std::vector<uint8_t> record(23, 0);
    record[0] = 1;
    record[21] = 0x0f;
    EXPECT_EQ(lc::LengthSizeOf(record), 4);
    record[21] = 0x0d;
    EXPECT_EQ(lc::LengthSizeOf(record), 2);
    EXPECT_EQ(lc::LengthSizeOf(std::span(record).first(21)), 0);
    record[0] = 0;
    record[2] = 1;
    EXPECT_EQ(lc::LengthSizeOf(record), 0) << "it begins with a start code";
    EXPECT_EQ(lc::LengthSizeOf({}), 0);
}

} // namespace
} // namespace lctest
