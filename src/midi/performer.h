#pragma once

// Plays a piece from wherever somebody wants to hear it, not louder than a file can be.

#include "midi/synthesizer.h"

namespace lc
{

class Performer
{
public:
    static constexpr int kRate = Synthesizer::kRate;
    static constexpr int kChannels = 2;

    Performer(const MidiFile& piece, std::shared_ptr<const SoundBank> bank);

    // The frames from a place on, with left and right by turns. The place and the length are multiples of a block. What
    // comes after the end is silence. Whoever goes on where he was before does not have to wait.
    void Play(int64_t firstFrame, std::span<int16_t> sound);

private:
    static constexpr int kBlock = Synthesizer::kBlock;

    using Block = std::array<float, static_cast<size_t>(kBlock) * kChannels>;

    void MoveTo(int64_t block);
    void Restart();
    void Prepare();
    void Next(std::span<float> sound);
    void SendUpTo(int64_t frame);

    const std::vector<MidiEvent>& m_events;
    const int64_t m_length; // in frames
    const std::shared_ptr<const SoundBank> m_bank;
    std::optional<Synthesizer> m_synthesizer;
    size_t m_event = 0;      // the next one
    int64_t m_block = 0;     // the one that the synthesizer plays next
    Block m_ahead{};         // the one before that, which nobody has heard yet
    float m_aheadFactor = 1; // how much quieter it has to be
    float m_factor = 1;      // how much quieter it is at its beginning
};

} // namespace lc
