#include "pch.h"

#include "midi/performer.h"
#include "common/ffmpeg.h"

#include <cmath>

namespace lc
{
namespace
{

constexpr int64_t kNowhere = -1;

int64_t FrameOf(int64_t time) noexcept
{
    return av_rescale(time, Performer::kRate, kTicksPerSecond);
}

} // namespace

Performer::Performer(const MidiFile& piece, std::shared_ptr<const SoundBank> bank)
    : m_events(piece.events), m_length(FrameOf(piece.duration)), m_bank(std::move(bank)), m_block(kNowhere)
{
}

void Performer::Play(int64_t firstFrame, std::span<int16_t> sound)
{
    constexpr size_t kSize = std::tuple_size_v<Block>;
    MoveTo(firstFrame / kBlock);
    for (size_t place = 0; place + kSize <= sound.size(); place += kSize)
    {
        Block block;
        Next(block);
        std::ranges::transform(block, sound.begin() + static_cast<ptrdiff_t>(place), [](float value) {
            return static_cast<int16_t>(std::lround(std::clamp(value * 32767, -32767.0f, 32767.0f)));
        });
    }
}

void Performer::MoveTo(int64_t block)
{
    // What was before is still in the room.
    constexpr int64_t kBefore = 2 * kRate / kBlock;
    if (m_block == block + 1)
    {
        return;
    }
    const int64_t start = std::max<int64_t>(block - kBefore, 0);
    if (m_block == kNowhere || m_block > start)
    {
        Restart();
    }
    while (m_block < start)
    {
        // Nobody hears afterwards that something has happened a millisecond too early.
        SendUpTo((m_block + 1) * kBlock - 1);
        const int64_t next = m_event < m_events.size() ? FrameOf(m_events[m_event].time) / kBlock : start;
        m_synthesizer->Skip(std::min(next, start) - m_block);
        m_block = std::min(next, start);
    }
    Prepare();
    m_factor = m_aheadFactor;
    while (m_block < block + 1)
    {
        Block unheard;
        Next(unheard);
    }
}

void Performer::Restart()
{
    m_synthesizer.emplace(m_bank);
    m_event = 0;
    m_block = 0;
}

void Performer::SendUpTo(int64_t frame)
{
    while (m_event < m_events.size() && FrameOf(m_events[m_event].time) <= frame)
    {
        m_synthesizer->Send(m_events[m_event++]);
    }
}

// Lets the synthesizer play one more block.
void Performer::Prepare()
{
    constexpr float kLoudness = 0.9f;
    constexpr float kLoudest = 0.94f;
    const int64_t begin = m_block * kBlock;
    for (int64_t frame = 0; frame < kBlock;)
    {
        SendUpTo(begin + frame);
        const int64_t next =
            m_event < m_events.size() ? std::min<int64_t>(FrameOf(m_events[m_event].time) - begin, kBlock) : kBlock;
        m_synthesizer->Play(std::span(m_ahead).subspan(static_cast<size_t>(frame) * kChannels,
                                                       static_cast<size_t>(next - frame) * kChannels));
        frame = next;
    }
    ++m_block;
    float peak = 0;
    for (float& value : m_ahead)
    {
        value *= kLoudness;
        peak = std::max(peak, std::abs(value));
    }
    m_aheadFactor = peak > kLoudest ? kLoudest / peak : 1;
}

// When many instruments play at the same time, all of them get quieter for a while, instead of being cut off. That
// begins one block before it is necessary, so that it is not heard.
void Performer::Next(std::span<float> sound)
{
    constexpr float kRecovery = 0.005f; // for every block. It takes about a quarter of a second.
    constexpr int64_t kFading = kRate / 2;
    const int64_t begin = (m_block - 1) * kBlock;
    const float needed = m_aheadFactor;
    std::ranges::copy(m_ahead, sound.begin());
    Prepare();
    const float next = std::min({needed, m_aheadFactor, m_factor + (1 - m_factor) * kRecovery});
    for (int frame = 0; frame < kBlock; ++frame)
    {
        const float share = static_cast<float>(frame) / kBlock;
        const int64_t rest = std::clamp<int64_t>(m_length - begin - frame, 0, kFading);
        const float factor = (m_factor + (next - m_factor) * share) * static_cast<float>(rest) / kFading;
        sound[2 * static_cast<size_t>(frame)] *= factor;
        sound[2 * static_cast<size_t>(frame) + 1] *= factor;
    }
    m_factor = next;
}

} // namespace lc
