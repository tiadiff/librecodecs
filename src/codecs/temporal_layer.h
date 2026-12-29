#pragma once

// HEVC can spread a film over temporal layers. The lowest one has few pictures per second, and each of the others adds
// some that may refer to those below, but never to one above. An encoder marks the pictures that no other of the same
// layer refers to, and FFmpeg takes that for pictures that nobody needs. That is only certain in the highest layer.
// Without one from the middle, those above cannot be decoded either, and would count as errors.

namespace lc
{

struct TemporalLayers
{
    int ofPicture = -1; // the layer of the picture in a packet, 0 for the lowest one; -1 if there is no picture
    int highest = -1;   // the highest one that pictures have from here on; -1 if the packet does not say
};

// What a packet says about the layers. Its units have start codes, or their lengths in front of them, in so many bytes.
TemporalLayers ReadTemporalLayers(std::span<const uint8_t> packet, int lengthSize = 0) noexcept;

// How many bytes such a length has according to the headers of the stream; 0 for start codes.
int LengthSizeOf(std::span<const uint8_t> headers) noexcept;

// The highest layer according to the headers of the stream; -1 if they do not say.
int HighestLayerIn(std::span<const uint8_t> headers) noexcept;

} // namespace lc
