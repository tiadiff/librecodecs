#pragma once

// The sounds of a synthesizer, from a file in the format DLS. Every Windows has one, with the instruments that Roland
// has made for it.

namespace lc
{

// How something rises after a key is pressed, falls to where it stays, and ends after the key is released. The times
// are in seconds. Those of the falls are for all the way down.
struct Envelope
{
    float attack = 0;
    float decay = 0;
    float sustain = 1; // the part that stays
    float release = 0;
    float attackByVelocity = 0; // how many times longer it is for the hardest touch, as a power of two
    float decayByKey = 0;       // the same for the highest key
};

struct Region
{
    uint8_t lowestKey = 0;
    uint8_t highestKey = 127;
    uint8_t lowestVelocity = 0;
    uint8_t highestVelocity = 127;
    uint16_t group = 0;      // if it has one, a key ends all others of the group. That is how a hi-hat is closed.
    bool canOverlap = false; // with itself, when the same key is pressed again
    std::span<const int16_t> samples;
    float rate = 0; // of the samples, in Hz
    float key = 60; // at which they sound as they are, with cents behind the point
    float gain = 0; // in decibels
    uint32_t loopStart = 0;
    uint32_t loopLength = 0; // zero for a sound that ends by itself

    Envelope volume; // from nothing to the loudest, in decibels but for the attack
    Envelope pitch;
    float pitchRange = 0;     // of the envelope, in cents
    float waveFrequency = 5;  // of vibrato and tremolo, in Hz
    float waveDelay = 0.01f;  // in seconds
    float vibrato = 0;        // in cents
    float vibratoByWheel = 0; // more of it, when the modulation wheel is up
    float tremolo = 0;        // in decibels
    float tremoloByWheel = 0;
    float pan = 0; // from -0.5 for the left to 0.5 for the right
};

struct Instrument
{
    bool isDrums = false;
    uint8_t bank = 0;
    uint8_t program = 0;
    std::vector<Region> regions;
};

class SoundBank
{
public:
    // Throws MF_E_INVALID_FILE_FORMAT if this is not one.
    explicit SoundBank(std::vector<uint8_t> file);

    SoundBank(const SoundBank&) = delete;
    SoundBank& operator=(const SoundBank&) = delete;

    // The one that belongs to Windows, or nothing where somebody has removed it. It stays in memory while it is used.
    static std::shared_ptr<const SoundBank> OfWindows();

    // A variation of an instrument that is not there sounds like the usual one. Null if there is not even that.
    const Instrument* Find(bool isDrums, uint8_t bank, uint8_t program) const noexcept;

    std::span<const Instrument> Instruments() const noexcept { return m_instruments; }

private:
    const std::vector<uint8_t> m_file;
    std::deque<std::vector<int16_t>> m_converted; // samples that are different in the file
    std::vector<Instrument> m_instruments;
};

} // namespace lc
