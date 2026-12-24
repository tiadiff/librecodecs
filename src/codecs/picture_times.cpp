#include "pch.h"

#include "codecs/picture_times.h"

namespace lc
{
namespace
{

// More than any decoder has under way at once. Those that wait for a key frame may take in much more.
constexpr size_t kMaxWaiting = 100;

} // namespace

void PictureTimes::Reset() noexcept
{
    m_waiting.clear();
    m_newest = INT64_MIN;
    m_isDecodingOrder = true;
}

void PictureTimes::Add(const AVPacket& packet)
{
    // A source that knows when pictures are to be shown goes back in time at the first one that is decoded too early.
    const int64_t time = packet.pts != AV_NOPTS_VALUE ? packet.pts : packet.dts;
    if (time == AV_NOPTS_VALUE || time <= m_newest)
    {
        m_isDecodingOrder = false;
        m_waiting.clear();
    }
    if (!m_isDecodingOrder)
    {
        return;
    }
    m_newest = time;
    if (m_waiting.size() == kMaxWaiting)
    {
        m_waiting.pop_front();
    }
    m_waiting.push_back({time, packet.dts});
}

int64_t PictureTimes::TimeOf(const AVFrame& frame, int heldBack)
{
    if (!m_isDecodingOrder)
    {
        return frame.best_effort_timestamp;
    }
    // A picture comes out when the decoder takes in a certain other packet. If there are too many before that one,
    // the first of them had no picture: it was damaged, or only said that nothing has changed.
    const auto trigger = std::ranges::find(m_waiting, frame.pkt_dts, &Waiting::dts);
    if (trigger != m_waiting.end())
    {
        const auto surplus = std::distance(m_waiting.begin(), trigger) - heldBack;
        m_waiting.erase(m_waiting.begin(), m_waiting.begin() + std::max<ptrdiff_t>(surplus, 0));
    }
    if (m_waiting.empty())
    {
        return frame.best_effort_timestamp;
    }
    const int64_t next = m_waiting.front().time;
    m_waiting.pop_front();

    // As long as the order stays the same, a picture knows best when it is to be shown.
    m_sortsPictures |= heldBack > 0 && frame.pict_type == AV_PICTURE_TYPE_B;
    return m_sortsPictures || frame.pts == AV_NOPTS_VALUE ? next : frame.pts;
}

} // namespace lc
