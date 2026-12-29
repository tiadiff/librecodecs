#include "pch.h"

#include "codecs/packet_history.h"

namespace lc
{
namespace
{

// Hardly any film has more between two key frames. If one does, it goes on at the next one.
constexpr size_t kMaxPackets = 1000;
constexpr size_t kMaxSize = 64 * 1024 * 1024;

bool IsKeyFrame(const AVPacket& packet) noexcept
{
    return (packet.flags & AV_PKT_FLAG_KEY) != 0;
}

} // namespace

// VP9 and AV1 can show a picture later than it was decoded. Then its number is that of the wrong packet, but the time
// is right.
template <typename T>
PacketHistory::Identity PacketHistory::IdentityOf(const T& packetOrPicture) noexcept
{
    const int64_t time = packetOrPicture.pts;
    return {time, time == AV_NOPTS_VALUE ? reinterpret_cast<uintptr_t>(packetOrPicture.opaque) : 0};
}

void PacketHistory::Clear() noexcept
{
    m_entries.clear();
    m_size = 0;
    m_waitsForKeyFrame = false;
    m_deliveries.clear();
}

void PacketHistory::Forget(size_t count)
{
    for (; count > 0; --count)
    {
        m_size -= static_cast<size_t>(m_entries.front().packet->size);
        m_entries.pop_front();
    }
}

PacketPtr PacketHistory::Add(const AVPacket& packet, bool mayBeLeftOut)
{
    PacketPtr numbered = ClonePacket(packet);
    if (numbered->pts == AV_NOPTS_VALUE && !numbered->opaque)
    {
        numbered->opaque = reinterpret_cast<void*>(m_next++);
    }
    if (m_waitsForKeyFrame && !IsKeyFrame(packet))
    {
        return numbered;
    }
    m_waitsForKeyFrame = false;
    m_entries.push_back({ClonePacket(*numbered), false, mayBeLeftOut});
    m_size += static_cast<size_t>(packet.size);
    if (m_entries.size() > kMaxPackets || m_size > kMaxSize)
    {
        // The others are of no use without the first one.
        Forget(m_entries.size());
        m_waitsForKeyFrame = true;
    }
    return numbered;
}

bool PacketHistory::IsRepeated(const AVFrame& picture) const
{
    return m_deliveries.contains(IdentityOf(picture));
}

void PacketHistory::Deliver(const AVFrame& picture)
{
    const Identity identity = IdentityOf(picture);
    m_deliveries.erase(identity);
    const auto entry =
        std::ranges::find(m_entries, identity, [](const Entry& entry) { return IdentityOf(*entry.packet); });
    if (entry == m_entries.end())
    {
        return;
    }
    entry->isDelivered = true;
    // Some sources take every picture that is not predicted for a key frame, although later ones may refer to those
    // before it. The decoder knows better.
    if (IsKeyFrame(*entry->packet) && (picture.flags & AV_FRAME_FLAG_KEY) != 0)
    {
        // Whatever was decoded before a key frame is also shown before it, so all of that is out.
        Forget(static_cast<size_t>(entry - m_entries.begin()));
    }
}

std::deque<PacketHistory::Remembered> PacketHistory::Take()
{
    std::deque<Remembered> packets;
    for (Entry& entry : m_entries)
    {
        if (entry.isDelivered)
        {
            m_deliveries.insert(IdentityOf(*entry.packet));
        }
        packets.push_back({std::move(entry.packet), entry.mayBeLeftOut});
    }
    m_entries.clear();
    m_size = 0;
    return packets;
}

} // namespace lc
