// How many pictures a film loses because the computer is too slow for it.

#include "pch.h"

#include "transforms/lateness.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

constexpr int64_t kMillisecond = 10'000;
constexpr int64_t kEarly = -28 * kMillisecond; // what the media engine reports when everything is fine

TEST(Lateness, DoesNotMindWhatNobodyNotices)
{
    lc::Lateness lateness;
    EXPECT_TRUE(lateness.Note(INT64_MIN, 0));
    EXPECT_EQ(lateness.Share(), 0);
    for (int64_t now = 0; now < 1000; ++now)
    {
        EXPECT_TRUE(lateness.Note(now % 2 ? kEarly : 10 * kMillisecond, now * 40 * kMillisecond));
        EXPECT_EQ(lateness.Share(), 0);
    }
}

TEST(Lateness, LeavesOutMoreTheLaterItIs)
{
    lc::Lateness lateness;
    double before = 0;
    for (const int64_t lag : {15, 20, 30, 40, 50})
    {
        lateness.Note(lag * kMillisecond, 0);
        EXPECT_GT(lateness.Share(), before) << lag << " ms";
        before = lateness.Share();
    }
    EXPECT_EQ(lateness.Share(), 1);
    lateness.Note(INT64_MAX, 0);
    EXPECT_EQ(lateness.Share(), 1);

    // As soon as it has caught up, there is no reason to do without anything.
    lateness.Note(kEarly, 0);
    EXPECT_EQ(lateness.Share(), 0);
    lateness.Note(5000 * kMillisecond, 0);
    lateness.Reset();
    EXPECT_EQ(lateness.Share(), 0) << "after a jump";
}

TEST(Lateness, SaysWhenThatIsNotEnough)
{
    lc::Lateness lateness;
    int64_t now = 0;
    const auto note = [&](int64_t lag, int pictures) {
        bool isEnough = true;
        for (int i = 0; i < pictures; ++i)
        {
            now += 40 * kMillisecond;
            isEnough = lateness.Note(lag * kMillisecond, now);
        }
        return isEnough;
    };
    EXPECT_TRUE(note(200, 20)) << "it takes a while to catch up";
    EXPECT_TRUE(note(60, 1));
    EXPECT_TRUE(note(200, 20)) << "it had almost done so";
    EXPECT_FALSE(note(200, 10));
    EXPECT_EQ(lateness.Share(), 1) << "it still helps";
    EXPECT_TRUE(note(60, 1));
}

} // namespace
} // namespace lctest
