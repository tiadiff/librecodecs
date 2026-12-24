// When to show pictures whose source only knows in which order they are decoded.

#include "pch.h"

#include "codecs/picture_times.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

// Goes through packets the way the decoders for MPEG do, and tells when each picture is shown. I and P are pictures
// that others are predicted from. They wait for the next one of their kind, while B is shown at once. A dash is a
// packet without a picture. The packets have the given times, or are numbered.
std::vector<int64_t> Show(std::string_view packets, const std::vector<int64_t>& given = {})
{
    lc::PictureTimes times;
    std::vector<int64_t> shown;
    const auto timeOf = [&](size_t packet) { return given.empty() ? static_cast<int64_t>(packet) : given.at(packet); };
    const auto show = [&](size_t packet, int64_t trigger) {
        const lc::FramePtr frame = lc::AllocateFrame();
        frame->pts = timeOf(packet);
        frame->best_effort_timestamp = frame->pts;
        frame->pkt_dts = trigger;
        frame->pict_type = packets[packet] == 'B' ? AV_PICTURE_TYPE_B : AV_PICTURE_TYPE_P;
        shown.push_back(times.TimeOf(*frame, 1));
    };

    std::optional<size_t> waiting;
    for (size_t i = 0; i < packets.size(); ++i)
    {
        const lc::PacketPtr packet = lc::AllocatePacket();
        packet->pts = timeOf(i);
        packet->dts = packet->pts;
        times.Add(*packet);
        if (packets[i] == 'B')
        {
            show(i, packet->dts);
        }
        else if (packets[i] != '-')
        {
            if (waiting)
            {
                show(*waiting, packet->dts);
            }
            waiting = i;
        }
    }
    if (waiting)
    {
        show(*waiting, AV_NOPTS_VALUE);
    }
    return shown;
}

using Times = std::vector<int64_t>;

TEST(PictureTimes, FollowTheOrderInWhichPicturesAreShown)
{
    EXPECT_EQ(Show("IPBBPBBP"), (Times{0, 1, 2, 3, 4, 5, 6, 7}));
    EXPECT_EQ(Show("IPPPP"), (Times{0, 1, 2, 3, 4}));
}

TEST(PictureTimes, SurviveLostPictures)
{
    EXPECT_EQ(Show("IPBB-PBBPBB"), (Times{0, 1, 2, 4, 5, 6, 7, 8, 9, 10}));
    EXPECT_EQ(Show("I-PP"), (Times{0, 2, 3}));
}

TEST(PictureTimes, StayAsTheyAreWhenTheSourceKnowsThem)
{
    EXPECT_EQ(Show("IPBBPBB", {0, 30, 10, 20, 60, 40, 50}), (Times{0, 10, 20, 30, 40, 50, 60}));
    EXPECT_EQ(Show("IPPP", {0, 10, 50, 60}), (Times{0, 10, 50, 60}));
}

} // namespace
} // namespace lctest
