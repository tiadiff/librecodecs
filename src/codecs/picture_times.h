#pragma once

// Tells when the pictures of a video are to be shown, also when their source does not know it.
//
// An AVI file only has pictures that follow each other. What its source takes for the time of one is when it has to be
// decoded. That is not when it is shown as soon as some pictures are predicted from a later one: that one comes first,
// and waits in the decoder until its turn. Since each picture just takes the place of another, the times are right
// again when they are handed out in their order.

#include "common/ffmpeg.h"

#include <deque>

namespace lc
{

class PictureTimes
{
public:
    // Forgets the packets so far, before a jump.
    void Reset() noexcept;

    // Takes note of a packet that is about to be decoded.
    void Add(const AVPacket& packet);

    // Whether no packet so far was to be shown before an earlier one. If there are pictures that are shown in another
    // order all the same, their times only come out right when none of them is missing.
    bool IsDecodingOrder() const noexcept { return m_isDecodingOrder; }

    // When to show the picture that has come out of the decoder. The other number is how many it holds back to sort
    // them. AV_NOPTS_VALUE when nobody knows.
    int64_t TimeOf(const AVFrame& frame, int heldBack);

private:
    struct Waiting
    {
        int64_t time;
        int64_t dts;
    };

    std::deque<Waiting> m_waiting; // the packets whose pictures have not come out yet
    int64_t m_newest = INT64_MIN;  // the time of the last packet
    bool m_isDecodingOrder = true; // no packet so far is to be shown before an earlier one
    bool m_sortsPictures = false;  // the decoder has changed the order of the pictures
};

} // namespace lc
