#pragma once

// Turns the messages of a MIDI file into sound, with the instruments of a sound bank.

#include "midi/midi_file.h"
#include "midi/sound_bank.h"

namespace lc
{

// The echo of a room, which makes one out of many instruments.
class Room
{
public:
    explicit Room(int rate);

    // Adds what comes back from the walls to a sound with left and right by turns.
    void Play(std::span<const float> input, std::span<float> sound) noexcept;

private:
    static constexpr size_t kWalls = 8;

    struct Wall
    {
        std::vector<float> way; // what is on its way to it and back
        size_t place = 0;
        float reflection = 0;
        float dampened = 0; // high tones get lost sooner than others
    };

    std::array<Wall, kWalls> m_walls;
};

class Synthesizer
{
public:
    static constexpr int kRate = 48000;
    static constexpr int kBlock = 64; // frames. Everything that changes slowly is calculated once for so many.

    explicit Synthesizer(std::shared_ptr<const SoundBank> bank);

    void Send(const MidiEvent& event);

    // Plays the next frames, but not more than a block, with left and right by turns. The loudest sounds are far beyond
    // what fits into a file.
    void Play(std::span<float> sound);

    // Lets some blocks pass while nobody listens, which is much faster. What comes after them sounds the same, except
    // that nothing from before comes back from the walls of the room.
    void Skip(int64_t blocks);

private:
    enum class Stage : uint8_t
    {
        Attack,
        Decay,
        Sustain,
        Release,
        End,
    };

    // Where an envelope is.
    struct Course
    {
        Stage stage = Stage::Attack;
        float level = 0;
        float attack = 0; // seconds
        float decay = 0;
        float sustain = 1;
        float release = 0;

        void Advance(float seconds) noexcept;

        // For how many steps of this length nothing happens but a change in a straight line, and what is there after
        // them.
        int64_t StraightSteps(float seconds) const noexcept;
        void AdvanceStraight(float seconds, int64_t steps) noexcept;
    };

    struct Part
    {
        bool isDrums = false;
        uint8_t bankHigh = 0;
        uint8_t bankLow = 0;
        uint8_t program = 0;
        uint8_t volume = 100;
        uint8_t expression = 127;
        uint8_t pan = 64;
        uint8_t modulation = 0;
        uint8_t room = 40;
        bool hasPedal = false;
        int wheel = 0;          // between -8192 and 8191
        float wheelRange = 200; // cents
        float fineTuning = 0;
        float coarseTuning = 0;
        int parameter = kNoParameter; // which one the next number is for
        const Instrument* instrument = nullptr;
        float loudness = 0; // decibels, of volume and expression
    };

    struct Voice
    {
        const Region* region = nullptr;
        uint8_t part = 0;
        uint8_t key = 0;
        bool isHeld = true;
        float loudness = 0;    // decibels, without what can still change
        float pitch = 0;       // cents, the same
        uint64_t position = 0; // in the samples, with 32 bits after the point, as if a loop were not one
        float age = 0;         // seconds
        Course volume;
        Course bend;
        bool isNew = true;
        float left = 0; // how loud it was at the end of the last block
        float right = 0;
    };

    // How a voice sounds for a while.
    struct Sound
    {
        uint64_t step = 0; // from one frame to the next, in the samples
        float loudness = 0;
    };

    static constexpr int kNoParameter = 0x3fff;

    void Reset(MidiStandard standard);
    void Press(uint8_t part, uint8_t key, uint8_t velocity);
    void Release(uint8_t part, uint8_t key);
    void Control(uint8_t part, uint8_t controller, uint8_t value);
    void SetParameter(Part& part, bool isFine, uint8_t value) noexcept;
    void ReleasePedal(uint8_t part) noexcept;
    void ChooseInstrument(Part& part) noexcept;
    static void SetLoudness(Part& part) noexcept;
    static void LetGo(Voice& voice) noexcept;
    static void Cut(Voice& voice) noexcept;
    float WaveOf(const Voice& voice) const noexcept;
    Sound Listen(const Voice& voice, float wave) const noexcept;
    void Advance(Voice& voice, const Sound& sound, int frames) const noexcept;
    void Skip(Voice& voice, int64_t blocks) const noexcept;
    void Play(Voice& voice, const Sound& sound, std::span<float> output) noexcept;
    void ForgetVoices();

    const std::shared_ptr<const SoundBank> m_bank;
    MidiStandard m_standard = MidiStandard::General;
    std::array<Part, kMidiParts> m_parts;
    std::vector<Voice> m_voices; // from the oldest to the latest
    float m_loudness = 0;        // decibels, of everything
    Room m_room;
    std::array<float, kBlock> m_roomInput{};
};

} // namespace lc
