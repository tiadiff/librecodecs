#pragma once

// Remembers the packets since the last key frame, for when a graphics card gives up in the middle of a film. Another
// decoder can start there, and only delivers the pictures that nobody has yet.

#include "common/ffmpeg.h"

#include <deque>
#include <set>

namespace lc
{

class PacketHistory
{
public:
    // Forgets everything, before a jump.
    void Clear() noexcept;

    // Takes note of a packet that is about to be decoded, and returns the one to decode instead. If it has no time, it
    // gets a number, which decoders with AV_CODEC_FLAG_COPY_OPAQUE pass on to its picture. For a player that is late,
    // the picture may be left out if no other refers to it.
    PacketPtr Add(const AVPacket& packet, bool mayBeLeftOut = false);

    // Whether this picture has come out before, from the decoder that has given up.
    bool IsRepeated(const AVFrame& picture) const;

    // Takes note of a picture that has come out.
    void Deliver(const AVFrame& picture);

    // A packet for another decoder, which has to leave out the same pictures: they would come too late now. That one
    // may be left out does not mean that it was. If others refer to it, it may still wait in the decoder that has given
    // up.
    struct Remembered
    {
        PacketPtr packet;
        bool mayBeLeftOut;
    };

    // Hands over the packets for another decoder.
    std::deque<Remembered> Take();

private:
    // What a packet and its picture have in common.
    struct Identity
    {
        int64_t time;
        uintptr_t number;

        auto operator<=>(const Identity&) const = default;
    };

    struct Entry
    {
        PacketPtr packet;
        bool isDelivered;
        bool mayBeLeftOut;
    };

    template <typename T>
    static Identity IdentityOf(const T& packetOrPicture) noexcept;
    void Forget(size_t count);

    std::deque<Entry> m_entries;
    size_t m_size = 0;               // of all packets, in bytes
    bool m_waitsForKeyFrame = false; // there were too many
    uintptr_t m_next = 1;            // the number of the next packet
    std::set<Identity> m_deliveries; // packets that are decoded again although somebody has their pictures
};

} // namespace lc
