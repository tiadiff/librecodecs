// What another decoder needs when a graphics card gives up in the middle of a film.

#include "pch.h"

#include "codecs/packet_history.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

lc::PacketPtr MakePacket(bool isKeyFrame, int size = 10)
{
    lc::PacketPtr packet = lc::AllocatePacket();
    THROW_IF_FAILED(av_new_packet(packet.get(), size) == 0 ? S_OK : E_OUTOFMEMORY);
    packet->flags = isKeyFrame ? AV_PKT_FLAG_KEY : 0;
    return packet;
}

// The picture that a decoder makes of a packet.
lc::FramePtr PictureOf(const lc::PacketPtr& packet)
{
    lc::FramePtr picture = lc::AllocateFrame();
    picture->opaque = packet->opaque;
    picture->flags = (packet->flags & AV_PKT_FLAG_KEY) != 0 ? AV_FRAME_FLAG_KEY : 0;
    return picture;
}

// Takes note of packets that belong to a key frame (K) and to others (p).
std::vector<lc::PacketPtr> AddAll(lc::PacketHistory& history, std::string_view kinds)
{
    std::vector<lc::PacketPtr> packets;
    for (const char kind : kinds)
    {
        packets.push_back(history.Add(*MakePacket(kind == 'K')));
    }
    return packets;
}

TEST(PacketHistory, BeginsWithTheLastKeyFrameThatWasSeen)
{
    lc::PacketHistory history;
    const auto packets = AddAll(history, "KppKp");
    history.Deliver(*PictureOf(packets[0]));
    history.Deliver(*PictureOf(packets[2]));
    // The decoder may still hold back what comes before the second key frame.
    history.Deliver(*PictureOf(packets[1]));
    EXPECT_EQ(lc::PacketHistory(std::move(history)).Take().size(), 5u);

    lc::PacketHistory later;
    const auto others = AddAll(later, "KppKp");
    for (const size_t shown : {0, 1, 2, 3})
    {
        later.Deliver(*PictureOf(others[shown]));
    }
    const auto taken = later.Take();
    ASSERT_EQ(taken.size(), 2u);
    EXPECT_EQ(taken[0].packet->opaque, others[3]->opaque);
    EXPECT_TRUE(later.Take().empty());
}

TEST(PacketHistory, DoesNotBelieveInEveryKeyFrame)
{
    lc::PacketHistory history;
    const auto packets = AddAll(history, "KpKp");
    for (const lc::PacketPtr& packet : packets)
    {
        const lc::FramePtr picture = PictureOf(packet);
        // The second one is only not predicted from others, but what follows may still need the first.
        picture->flags = packet == packets[2] ? 0 : picture->flags;
        history.Deliver(*picture);
    }
    EXPECT_EQ(history.Take().size(), 4u);
}

TEST(PacketHistory, KnowsWhichPicturesAreOut)
{
    lc::PacketHistory history;
    const auto packets = AddAll(history, "Kppp");
    history.Deliver(*PictureOf(packets[0]));
    history.Deliver(*PictureOf(packets[2]));
    EXPECT_FALSE(history.IsRepeated(*PictureOf(packets[0]))) << "nobody decodes it again";

    // Another graphics card gets them, delivers the first picture again, and gives up as well.
    for (const auto& [packet, mayBeLeftOut] : history.Take())
    {
        EXPECT_EQ(history.Add(*packet, mayBeLeftOut)->opaque, packet->opaque);
    }
    EXPECT_TRUE(history.IsRepeated(*PictureOf(packets[0])));
    EXPECT_TRUE(history.IsRepeated(*PictureOf(packets[2])));
    EXPECT_FALSE(history.IsRepeated(*PictureOf(packets[1])));
    history.Deliver(*PictureOf(packets[0]));
    EXPECT_FALSE(history.IsRepeated(*PictureOf(packets[0])));

    // So it is the turn of the processor.
    EXPECT_EQ(history.Take().size(), 4u);
    EXPECT_TRUE(history.IsRepeated(*PictureOf(packets[0])));
    EXPECT_TRUE(history.IsRepeated(*PictureOf(packets[2])));
    EXPECT_FALSE(history.IsRepeated(*PictureOf(packets[1])));
    EXPECT_FALSE(history.IsRepeated(*PictureOf(packets[3])));
    EXPECT_FALSE(history.IsRepeated(*lc::AllocateFrame())) << "a packet without a number";

    history.Clear();
    EXPECT_FALSE(history.IsRepeated(*PictureOf(packets[2]))) << "after a jump";
}

// Every decoder has to leave out the same pictures. But nobody can tell from outside whether one that may be left out
// really was, or still waits because others refer to it. So it only counts as shown when it has come out.
TEST(PacketHistory, RemembersWhatMayBeLeftOut)
{
    lc::PacketHistory history;
    const auto first = history.Add(*MakePacket(true));
    const auto pending = history.Add(*MakePacket(false), true);
    const auto last = history.Add(*MakePacket(false));
    history.Deliver(*PictureOf(first));
    for (int handover = 0; handover < 2; ++handover)
    {
        const auto packets = history.Take();
        ASSERT_EQ(packets.size(), 3u);
        EXPECT_FALSE(packets[0].mayBeLeftOut);
        EXPECT_TRUE(packets[1].mayBeLeftOut);
        EXPECT_FALSE(packets[2].mayBeLeftOut);
        EXPECT_TRUE(history.IsRepeated(*PictureOf(first)));
        EXPECT_FALSE(history.IsRepeated(*PictureOf(pending)));
        EXPECT_FALSE(history.IsRepeated(*PictureOf(last)));
        for (const auto& [packet, mayBeLeftOut] : packets)
        {
            history.Add(*packet, mayBeLeftOut);
        }
        history.Deliver(*PictureOf(first));
    }
}

// Decoders for VP9 and AV1 have it from the packet with which they have decoded a picture, not from the one that shows
// it.
TEST(PacketHistory, BelievesTheTimeMoreThanTheNumber)
{
    lc::PacketHistory history;
    std::vector<lc::PacketPtr> packets;
    for (int64_t time = 0; time < 4; ++time)
    {
        const lc::PacketPtr packet = MakePacket(time == 0);
        packet->pts = time * 100;
        packets.push_back(history.Add(*packet));
    }
    const auto pictureAt = [&](int64_t time) {
        lc::FramePtr picture = PictureOf(packets[1]);
        picture->pts = time * 100;
        return picture;
    };
    history.Deliver(*pictureAt(0));
    history.Deliver(*pictureAt(1));
    history.Deliver(*pictureAt(2));
    EXPECT_EQ(history.Take().size(), 4u);
    EXPECT_TRUE(history.IsRepeated(*pictureAt(2)));
    EXPECT_FALSE(history.IsRepeated(*pictureAt(3)));
}

TEST(PacketHistory, DoesNotTakeAllMemory)
{
    lc::PacketHistory history;
    history.Add(*MakePacket(true));
    for (int i = 0; i < 20; ++i)
    {
        history.Add(*MakePacket(false, 5 * 1024 * 1024));
    }
    EXPECT_TRUE(history.Take().empty()) << "without the key frame, the others are of no use";
    AddAll(history, "ppKpp");
    EXPECT_EQ(history.Take().size(), 3u);

    AddAll(history, "K" + std::string(5000, 'p'));
    EXPECT_TRUE(history.Take().empty());
}

} // namespace
} // namespace lctest
