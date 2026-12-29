#include "pch.h"

#include "midi/synthesizer.h"

#include <cmath>
#include <numbers>

#include <xmmintrin.h>

namespace lc
{
namespace
{

constexpr float kSilence = -96;     // decibels. That is where the end of an envelope is.
constexpr size_t kMostVoices = 256; // at the same time
constexpr float kCutTime = 0.02f;   // seconds, for a voice that has to make room for another one
constexpr int kHighestStep = 16;    // samples from one frame to the next, for a sound that is much too high
constexpr float kTwoPi = 2 * std::numbers::pi_v<float>;

// How loud a number between 0 and 127 is. The standard asks for this curve.
float DecibelsOf(int value) noexcept
{
    return value > 0 ? 40 * std::log10(static_cast<float>(value) / 127) : 2 * kSilence;
}

float FactorOf(float decibels) noexcept
{
    return std::exp2(decibels * 0.166096404744f); // the logarithm of 10 to the base of 2, divided by 20
}

// Between two samples are the ones that a perfect filter would find there. Eight neighbours are enough for that.
constexpr int kNeighbours = 8;
constexpr int kPlacesBetween = 256;
struct alignas(16) Weights
{
    float values[kPlacesBetween][kNeighbours];
};

const Weights& InterpolationWeights() noexcept
{
    static const Weights s_weights = [] {
        constexpr double kPi = std::numbers::pi;
        constexpr double kCutoff = 0.94;
        Weights weights{};
        for (int place = 0; place < kPlacesBetween; ++place)
        {
            double sum = 0;
            std::array<double, kNeighbours> values{};
            for (int i = 0; i < kNeighbours; ++i)
            {
                const double distance = i - (kNeighbours / 2 - 1) - static_cast<double>(place) / kPlacesBetween;
                const double sinc = distance == 0 ? 1 : std::sin(kPi * kCutoff * distance) / (kPi * kCutoff * distance);
                const double window = std::cos(kPi * distance / (kNeighbours + 0.5));
                values[i] = sinc * window * window;
                sum += values[i];
            }
            for (int i = 0; i < kNeighbours; ++i)
            {
                weights.values[place][i] = static_cast<float>(values[i] / sum);
            }
        }
        return weights;
    }();
    return s_weights;
}

// Copies samples from anywhere in a sound that may go on and on.
void ReadSamples(const Region& region, int64_t first, std::span<float> output) noexcept
{
    const auto size = static_cast<int64_t>(region.samples.size()); // with a loop, this is its end
    size_t i = 0;
    for (; i < output.size() && first < 0; ++i, ++first)
    {
        output[i] = 0;
    }
    if (region.loopLength > 0 && first >= size)
    {
        first = region.loopStart + (first - region.loopStart) % region.loopLength;
    }
    while (i < output.size())
    {
        const int64_t count = std::min(static_cast<int64_t>(output.size() - i), size - first);
        for (int64_t j = 0; j < count; ++j)
        {
            output[i++] = region.samples[static_cast<size_t>(first + j)];
        }
        if (region.loopLength == 0)
        {
            std::ranges::fill(output.subspan(i), 0.0f);
            return;
        }
        first = region.loopStart;
    }
}

} // namespace

// --- The room -------------------------------------------------------------------------------------------------------

Room::Room(int rate)
{
    constexpr float kTime = 1.4f; // seconds until it is quiet again
    constexpr std::array<float, kWalls> kWays = {0.0297f, 0.0349f, 0.0397f, 0.0443f,
                                                 0.0499f, 0.0557f, 0.0611f, 0.0673f};
    for (size_t i = 0; i < kWalls; ++i)
    {
        Wall& wall = m_walls[i];
        wall.way.resize(static_cast<size_t>(kWays[i] * static_cast<float>(rate)) | 1);
        wall.reflection = std::pow(10.0f, -3 * kWays[i] / kTime);
    }
}

void Room::Play(std::span<const float> input, std::span<float> sound) noexcept
{
    constexpr float kDampening = 0.35f;
    constexpr float kShare = 0.35355339f; // so that nothing gets louder on its way from all walls to all others
    constexpr float kLoudness = 0.5f;
    for (size_t frame = 0; frame < input.size(); ++frame)
    {
        std::array<float, kWalls> waves;
        for (size_t i = 0; i < kWalls; ++i)
        {
            Wall& wall = m_walls[i];
            wall.dampened += (1 - kDampening) * (wall.way[wall.place] - wall.dampened);
            waves[i] = wall.dampened * wall.reflection;
        }
        sound[2 * frame] += kLoudness * (waves[0] - waves[2] + waves[4] - waves[6]);
        sound[2 * frame + 1] += kLoudness * (waves[1] - waves[3] + waves[5] - waves[7]);
        // Everything that comes from one wall goes to all of them.
        for (size_t distance = 1; distance < kWalls; distance *= 2)
        {
            for (size_t i = 0; i < kWalls; ++i)
            {
                if ((i & distance) == 0)
                {
                    const float first = waves[i];
                    const float second = waves[i + distance];
                    waves[i] = first + second;
                    waves[i + distance] = first - second;
                }
            }
        }
        for (size_t i = 0; i < kWalls; ++i)
        {
            Wall& wall = m_walls[i];
            wall.way[wall.place] = waves[i] * kShare + input[frame] * kShare;
            wall.place = wall.place + 1 < wall.way.size() ? wall.place + 1 : 0;
        }
    }
}

// --- What a voice does while it sounds ------------------------------------------------------------------------------

void Synthesizer::Course::Advance(float seconds) noexcept
{
    switch (stage)
    {
    case Stage::Attack:
        level = seconds < attack ? level + seconds / attack : 1;
        if (level >= 1)
        {
            level = 1;
            stage = Stage::Decay;
        }
        break;
    case Stage::Decay:
        level = seconds < decay ? level - seconds / decay : sustain;
        if (level <= sustain)
        {
            level = sustain;
            stage = sustain > 0 ? Stage::Sustain : Stage::End;
        }
        break;
    case Stage::Release:
        level = seconds < release ? level - seconds / release : 0;
        if (level <= 0)
        {
            level = 0;
            stage = Stage::End;
        }
        break;
    default:
        break;
    }
}

int64_t Synthesizer::Course::StraightSteps(float seconds) const noexcept
{
    const auto steps = [&](float distance, float time) {
        // One less, because the numbers are not exact.
        return time > 0 ? std::max(static_cast<int64_t>(distance * time / seconds) - 1, int64_t{0}) : 0;
    };
    switch (stage)
    {
    case Stage::Attack:
        return steps(1 - level, attack);
    case Stage::Decay:
        return steps(level - sustain, decay);
    case Stage::Release:
        return steps(level, release);
    default:
        return INT64_MAX;
    }
}

void Synthesizer::Course::AdvanceStraight(float seconds, int64_t steps) noexcept
{
    const float time = seconds * static_cast<float>(steps);
    switch (stage)
    {
    case Stage::Attack:
        level += time / attack;
        break;
    case Stage::Decay:
        level -= time / decay;
        break;
    case Stage::Release:
        level -= time / release;
        break;
    default:
        break;
    }
}

// Where vibrato and tremolo are, between -1 and 1.
float Synthesizer::WaveOf(const Voice& voice) const noexcept
{
    const float age = voice.age - voice.region->waveDelay;
    const float periods = age * voice.region->waveFrequency;
    return age > 0 ? std::sin(kTwoPi * (periods - std::floor(periods))) : 0;
}

Synthesizer::Sound Synthesizer::Listen(const Voice& voice, float wave) const noexcept
{
    const Region& region = *voice.region;
    const Part& part = m_parts[voice.part];
    const float wheel = static_cast<float>(part.modulation) / 127;
    const float vibrato = region.vibrato + region.vibratoByWheel * wheel;
    const float tremolo = region.tremolo + region.tremoloByWheel * wheel;
    const float pitch = voice.pitch + part.coarseTuning + part.fineTuning +
                        static_cast<float>(part.wheel) / 8192 * part.wheelRange + voice.bend.level * region.pitchRange +
                        wave * vibrato;
    const double step = std::min(double{std::exp2(pitch / 1200)} * region.rate / kRate, double{kHighestStep});
    return {static_cast<uint64_t>(step * 4294967296.0), voice.loudness + part.loudness + m_loudness + wave * tremolo};
}

void Synthesizer::Advance(Voice& voice, const Sound& sound, int frames) const noexcept
{
    const float seconds = static_cast<float>(frames) / kRate;
    voice.position += sound.step * static_cast<uint64_t>(frames);
    voice.age += seconds;
    voice.volume.Advance(seconds);
    voice.bend.Advance(seconds);
    const bool isOver =
        voice.region->loopLength == 0 && (voice.position >> 32) >= voice.region->samples.size() + kNeighbours;
    if (isOver)
    {
        voice.volume.stage = Stage::End;
    }
}

// Goes the same way as when it is played, but in large steps where only the volume changes. Nobody can hear afterwards
// whether it has vibrated.
void Synthesizer::Skip(Voice& voice, int64_t blocks) const noexcept
{
    constexpr float kSeconds = static_cast<float>(kBlock) / kRate;
    while (blocks > 0 && voice.volume.stage != Stage::End)
    {
        const bool isBending =
            voice.region->pitchRange != 0 && voice.bend.stage != Stage::Sustain && voice.bend.stage != Stage::End;
        const int64_t steps =
            isBending ? 0
                      : std::min({blocks, voice.volume.StraightSteps(kSeconds), voice.bend.StraightSteps(kSeconds)});
        const Sound sound = Listen(voice, 0);
        if (steps > 1)
        {
            voice.volume.AdvanceStraight(kSeconds, steps);
            voice.bend.AdvanceStraight(kSeconds, steps);
            voice.age += kSeconds * static_cast<float>(steps);
            voice.position += sound.step * static_cast<uint64_t>(steps * kBlock);
            blocks -= steps;
        }
        else
        {
            Advance(voice, sound, kBlock);
            --blocks;
        }
    }
}

void Synthesizer::Play(Voice& voice, const Sound& sound, std::span<float> output) noexcept
{
    constexpr size_t kMostSamples = kHighestStep * kBlock + kNeighbours + 1;
    const auto frames = static_cast<int>(output.size() / 2);
    const Region& region = *voice.region;
    const Part& part = m_parts[voice.part];

    Advance(voice, sound, frames);
    const bool isRising = voice.volume.stage == Stage::Attack;
    const float decibels = sound.loudness + (isRising ? 0 : (1 - voice.volume.level) * kSilence);
    float factor = FactorOf(decibels) * (isRising ? voice.volume.level : 1) / 32768;
    if (voice.volume.stage == Stage::End)
    {
        factor = 0;
    }
    const float pan = std::clamp(0.5f + region.pan + static_cast<float>(part.pan - 64) / 126, 0.0f, 1.0f);
    const float left = factor * std::sqrt(2 * (1 - pan));
    const float right = factor * std::sqrt(2 * pan);
    if (voice.isNew)
    {
        // A sound that begins at once must not be faded in.
        const bool isSoft = isRising || voice.volume.attack > 0;
        voice.left = isSoft ? 0 : left;
        voice.right = isSoft ? 0 : right;
        voice.isNew = false;
    }

    const uint64_t begin = voice.position - sound.step * static_cast<uint64_t>(frames);
    const uint64_t offset = begin & 0xffffffff;
    const size_t count =
        static_cast<size_t>((offset + sound.step * static_cast<uint64_t>(frames - 1)) >> 32) + kNeighbours;
    std::array<float, kMostSamples> samples;
    ReadSamples(region, static_cast<int64_t>(begin >> 32) - (kNeighbours / 2 - 1),
                std::span(samples).first(std::min(count, kMostSamples)));

    const Weights& weights = InterpolationWeights();
    const float share = 1.0f / static_cast<float>(frames);
    const float leftStep = (left - voice.left) * share;
    const float rightStep = (right - voice.right) * share;
    const float room = static_cast<float>(part.room) / 127 * 0.5f;
    float leftNow = voice.left;
    float rightNow = voice.right;
    uint64_t place = offset;
    for (int frame = 0; frame < frames; ++frame, place += sound.step)
    {
        const float* const neighbours = samples.data() + (place >> 32);
        const float* const row = weights.values[(place >> 24) & 0xff];
        const __m128 products = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(neighbours), _mm_load_ps(row)),
                                           _mm_mul_ps(_mm_loadu_ps(neighbours + 4), _mm_load_ps(row + 4)));
        const __m128 pairs = _mm_add_ps(products, _mm_movehl_ps(products, products));
        const float value = _mm_cvtss_f32(_mm_add_ss(pairs, _mm_shuffle_ps(pairs, pairs, 1)));
        leftNow += leftStep;
        rightNow += rightStep;
        output[2 * frame] += value * leftNow;
        output[2 * frame + 1] += value * rightNow;
        m_roomInput[frame] += value * (leftNow + rightNow) * room;
    }
    voice.left = left;
    voice.right = right;
}

// --- The synthesizer ------------------------------------------------------------------------------------------------

Synthesizer::Synthesizer(std::shared_ptr<const SoundBank> bank) : m_bank(std::move(bank)), m_room(kRate)
{
    Reset(MidiStandard::General);
}

void Synthesizer::Reset(MidiStandard standard)
{
    constexpr size_t kDrums = 9; // the tenth part of every cable
    m_standard = standard;
    m_loudness = 0;
    m_parts = {};
    for (size_t i = 0; i < m_parts.size(); ++i)
    {
        m_parts[i].isDrums = i % 16 == kDrums;
        SetLoudness(m_parts[i]);
        ChooseInstrument(m_parts[i]);
    }
    for (Voice& voice : m_voices)
    {
        Cut(voice);
    }
}

void Synthesizer::Play(std::span<float> sound)
{
    const auto input = std::span(m_roomInput).first(sound.size() / 2);
    std::ranges::fill(sound, 0.0f);
    std::ranges::fill(input, 0.0f);
    for (Voice& voice : m_voices)
    {
        Play(voice, Listen(voice, WaveOf(voice)), sound);
    }
    m_room.Play(input, sound);
    ForgetVoices();
}

void Synthesizer::Skip(int64_t blocks)
{
    for (Voice& voice : m_voices)
    {
        Skip(voice, blocks);
        voice.isNew = false;
    }
    ForgetVoices();
}

void Synthesizer::ForgetVoices()
{
    std::erase_if(m_voices, [](const Voice& voice) { return voice.volume.stage == Stage::End; });
}

void Synthesizer::Send(const MidiEvent& event)
{
    if (event.part >= m_parts.size())
    {
        return;
    }
    Part& part = m_parts[event.part];
    switch (event.kind)
    {
    case MidiEvent::Kind::NoteOff:
        Release(event.part, event.first);
        break;
    case MidiEvent::Kind::NoteOn:
        Press(event.part, event.first, event.second);
        break;
    case MidiEvent::Kind::Controller:
        Control(event.part, event.first, event.second);
        break;
    case MidiEvent::Kind::Program:
        part.program = event.first;
        ChooseInstrument(part);
        break;
    case MidiEvent::Kind::PitchWheel:
        part.wheel = (event.second << 7 | event.first) - 8192;
        break;
    case MidiEvent::Kind::Reset:
        Reset(static_cast<MidiStandard>(event.first));
        break;
    case MidiEvent::Kind::Volume:
        m_loudness = DecibelsOf(event.first);
        break;
    case MidiEvent::Kind::Drums:
        part.isDrums = event.first != 0;
        ChooseInstrument(part);
        break;
    default:
        break;
    }
}

void Synthesizer::ChooseInstrument(Part& part) noexcept
{
    constexpr uint8_t kYamahaDrums = 126; // and the one above it
    constexpr uint8_t kGeneralDrums = 120;
    const bool isYamaha = m_standard == MidiStandard::Yamaha;
    const bool isGeneral2 = m_standard == MidiStandard::General2;
    const bool isDrums =
        part.isDrums || (isYamaha && part.bankHigh >= kYamahaDrums) || (isGeneral2 && part.bankHigh == kGeneralDrums);
    // Only Roland has its variations where the sound bank of Windows has them.
    const bool hasVariations = !isDrums && !isYamaha && !isGeneral2;
    part.instrument = m_bank->Find(isDrums, hasVariations ? part.bankHigh : uint8_t{0}, part.program);
}

void Synthesizer::SetLoudness(Part& part) noexcept
{
    part.loudness = DecibelsOf(part.volume) + DecibelsOf(part.expression);
}

void Synthesizer::Press(uint8_t partNumber, uint8_t key, uint8_t velocity)
{
    const Part& part = m_parts[partNumber];
    if (!part.instrument)
    {
        return;
    }
    const size_t before = m_voices.size();
    for (const Region& region : part.instrument->regions)
    {
        if (key < region.lowestKey || key > region.highestKey || velocity < region.lowestVelocity ||
            velocity > region.highestVelocity)
        {
            continue;
        }
        for (Voice& other : std::span(m_voices).first(before))
        {
            const bool isSame = other.key == key && !region.canOverlap;
            const bool isInGroup = region.group != 0 && other.region->group == region.group;
            if (other.part == partNumber && (isSame || isInGroup))
            {
                Cut(other);
            }
        }
        Voice voice;
        voice.region = &region;
        voice.part = partNumber;
        voice.key = key;
        voice.loudness = DecibelsOf(velocity) + region.gain;
        voice.pitch = 100 * (static_cast<float>(key) - region.key);
        const auto prepare = [&](Course& course, const Envelope& envelope) {
            const float hardness = static_cast<float>(velocity) / 128;
            const float height = static_cast<float>(key) / 128;
            course.attack = envelope.attack * std::exp2(envelope.attackByVelocity * hardness);
            course.decay = envelope.decay * std::exp2(envelope.decayByKey * height);
            course.sustain = envelope.sustain;
            course.release = envelope.release;
        };
        prepare(voice.volume, region.volume);
        prepare(voice.bend, region.pitch);
        m_voices.push_back(voice);
    }
    while (m_voices.size() > kMostVoices)
    {
        // The oldest of those whose keys are not pressed any more, or else the oldest of all.
        const auto released = std::ranges::find(m_voices, false, &Voice::isHeld);
        m_voices.erase(released == m_voices.end() ? m_voices.begin() : released);
    }
}

void Synthesizer::LetGo(Voice& voice) noexcept
{
    for (Course* course : {&voice.volume, &voice.bend})
    {
        if (course == &voice.volume && course->stage == Stage::Attack)
        {
            // It rises in a straight line, but falls in decibels.
            course->level = std::max(0.0f, 1 - 20 * std::log10(std::max(course->level, 1e-5f)) / kSilence);
        }
        if (course->stage != Stage::End)
        {
            course->stage = Stage::Release;
        }
    }
}

void Synthesizer::Cut(Voice& voice) noexcept
{
    voice.isHeld = false;
    LetGo(voice);
    voice.volume.release = std::min(voice.volume.release, kCutTime);
}

void Synthesizer::Release(uint8_t part, uint8_t key)
{
    for (Voice& voice : m_voices)
    {
        if (voice.part == part && voice.key == key && voice.isHeld)
        {
            voice.isHeld = false;
            if (!m_parts[part].hasPedal)
            {
                LetGo(voice);
            }
        }
    }
}

void Synthesizer::ReleasePedal(uint8_t part) noexcept
{
    m_parts[part].hasPedal = false;
    for (Voice& voice : m_voices)
    {
        if (voice.part == part && !voice.isHeld && voice.volume.stage != Stage::Release)
        {
            LetGo(voice);
        }
    }
}

void Synthesizer::Control(uint8_t partNumber, uint8_t controller, uint8_t value)
{
    Part& part = m_parts[partNumber];
    switch (controller)
    {
    case 0:
        part.bankHigh = value; // this and the next one only count together with a program
        break;
    case 32:
        part.bankLow = value;
        break;
    case 1:
        part.modulation = value;
        break;
    case 6:
        SetParameter(part, false, value);
        break;
    case 38:
        SetParameter(part, true, value);
        break;
    case 7:
        part.volume = value;
        SetLoudness(part);
        break;
    case 10:
        part.pan = std::max<uint8_t>(value, 1);
        break;
    case 11:
        part.expression = value;
        SetLoudness(part);
        break;
    case 64:
        if (value >= 64)
        {
            part.hasPedal = true;
        }
        else
        {
            ReleasePedal(partNumber);
        }
        break;
    case 91:
        part.room = value;
        break;
    case 98: // a parameter of a single kind of synthesizer
    case 99:
        part.parameter = kNoParameter;
        break;
    case 100:
        part.parameter = (part.parameter & 0x3f80) | value;
        break;
    case 101:
        part.parameter = (part.parameter & 0x7f) | value << 7;
        break;
    case 120: // no sound any more
        for (Voice& voice : m_voices)
        {
            if (voice.part == partNumber)
            {
                Cut(voice);
            }
        }
        break;
    case 121:
        part.modulation = 0;
        part.expression = 127;
        part.wheel = 0;
        part.parameter = kNoParameter;
        SetLoudness(part);
        ReleasePedal(partNumber);
        break;
    case 123: // no key any more
    case 124: // these say something else as well, but always also that
    case 125:
    case 126:
    case 127:
        for (Voice& voice : m_voices)
        {
            if (voice.part == partNumber && voice.isHeld)
            {
                Release(partNumber, voice.key);
            }
        }
        break;
    default:
        break;
    }
}

void Synthesizer::SetParameter(Part& part, bool isFine, uint8_t value) noexcept
{
    switch (part.parameter)
    {
    case 0: // how far the wheel goes: semitones, and then cents
        part.wheelRange = isFine
                              ? std::floor(part.wheelRange / 100) * 100 + static_cast<float>(std::min<int>(value, 99))
                              : static_cast<float>(value) * 100;
        break;
    case 1:
        part.fineTuning = isFine ? part.fineTuning + static_cast<float>(value) * 100 / 8192
                                 : static_cast<float>(value - 64) * 100 / 64;
        break;
    case 2:
        part.coarseTuning = isFine ? part.coarseTuning : static_cast<float>(value - 64) * 100;
        break;
    default:
        break;
    }
}

} // namespace lc
