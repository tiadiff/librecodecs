#include "pch.h"

#include "midi/sound_bank.h"

extern "C"
{
#include <libavutil/intreadwrite.h>
#include <libavutil/macros.h>
}

#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>

namespace lc
{
namespace
{

using Bytes = std::span<const uint8_t>;

struct Chunk
{
    uint32_t name = 0; // of a list, what it is a list of
    Bytes content;
};

// Reads all chunks of a RIFF file on the same level.
template <typename Visit>
void ForEachChunk(Bytes data, Visit visit)
{
    constexpr size_t kHeader = 8;
    while (data.size() >= kHeader)
    {
        Chunk chunk{AV_RL32(data.data()), {}};
        const size_t size = AV_RL32(data.data() + 4);
        data = data.subspan(kHeader);
        chunk.content = data.first(std::min(size, data.size()));
        data = data.subspan(std::min(size + (size & 1), data.size()));
        const bool isList = chunk.name == MKTAG('L', 'I', 'S', 'T') || chunk.name == MKTAG('R', 'I', 'F', 'F');
        if (isList && chunk.content.size() >= 4)
        {
            chunk.name = AV_RL32(chunk.content.data());
            chunk.content = chunk.content.subspan(4);
        }
        visit(chunk);
    }
}

int Signed32(const uint8_t* data) noexcept
{
    return static_cast<int>(AV_RL32(data));
}

// Most numbers have 16 bits after the point.
float Fixed(int number) noexcept
{
    return static_cast<float>(number / 65536.0);
}

// Times are written as the logarithm of seconds, with 1200 for every doubling. The smallest number means none at all.
float SecondsOf(int time) noexcept
{
    constexpr float kLongest = 100;
    return time == INT_MIN ? 0 : std::min(std::exp2(Fixed(time) / 1200), kLongest);
}

// Frequencies are written as the pitch of a key, in cents, with key 69 for 440 Hz.
float FrequencyOf(int pitch) noexcept
{
    constexpr float kHighest = 100;
    return pitch == INT_MIN ? 0 : std::min(440 * std::exp2((Fixed(pitch) - 6900) / 1200), kHighest);
}

float DecibelsOf(int gain) noexcept
{
    return Fixed(gain) / 10;
}

// What depends on what, and how much.
void ReadConnections(Bytes data, Region& region)
{
    constexpr size_t kSize = 12;
    enum Source : uint16_t
    {
        kNothing = 0,
        kWave = 1,
        kVelocity = 2,
        kKey = 3,
        kPitchEnvelope = 5,
        kModulationWheel = 0x81,
    };
    if (data.size() < 8)
    {
        return;
    }
    const size_t header = AV_RL32(data.data());
    const size_t count = AV_RL32(data.data() + 4);
    data = data.subspan(std::min(header, data.size()));
    for (size_t i = 0; i < count && data.size() >= kSize; ++i, data = data.subspan(kSize))
    {
        const uint16_t source = AV_RL16(data.data());
        const uint16_t control = AV_RL16(data.data() + 2);
        const uint16_t destination = AV_RL16(data.data() + 4);
        const int scale = Signed32(data.data() + 8);
        const bool isPlain = source == kNothing && control == kNothing;
        const float level = std::clamp(Fixed(scale) / 1000, 0.0f, 1.0f);
        switch (destination)
        {
        case 0x001: // volume
            if (source == kWave && control == kNothing)
            {
                region.tremolo = DecibelsOf(scale);
            }
            else if (source == kWave && control == kModulationWheel)
            {
                region.tremoloByWheel = DecibelsOf(scale);
            }
            break;
        case 0x003: // pitch
            if (source == kWave && control == kNothing)
            {
                region.vibrato = Fixed(scale);
            }
            else if (source == kWave && control == kModulationWheel)
            {
                region.vibratoByWheel = Fixed(scale);
            }
            else if (source == kPitchEnvelope)
            {
                region.pitchRange = Fixed(scale);
            }
            break;
        case 0x004:
            if (isPlain)
            {
                region.pan = std::clamp(Fixed(scale) / 1000, -0.5f, 0.5f);
            }
            break;
        case 0x104:
            region.waveFrequency = isPlain ? FrequencyOf(scale) : region.waveFrequency;
            break;
        case 0x105:
            region.waveDelay = isPlain ? SecondsOf(scale) : region.waveDelay;
            break;
        case 0x206:
            isPlain ? region.volume.attack = SecondsOf(scale) : 0;
            region.volume.attackByVelocity = source == kVelocity ? Fixed(scale) / 1200 : region.volume.attackByVelocity;
            break;
        case 0x207:
            isPlain ? region.volume.decay = SecondsOf(scale) : 0;
            region.volume.decayByKey = source == kKey ? Fixed(scale) / 1200 : region.volume.decayByKey;
            break;
        case 0x209:
            region.volume.release = isPlain ? SecondsOf(scale) : region.volume.release;
            break;
        case 0x20a:
            region.volume.sustain = isPlain ? level : region.volume.sustain;
            break;
        case 0x30a:
            isPlain ? region.pitch.attack = SecondsOf(scale) : 0;
            region.pitch.attackByVelocity = source == kVelocity ? Fixed(scale) / 1200 : region.pitch.attackByVelocity;
            break;
        case 0x30b:
            isPlain ? region.pitch.decay = SecondsOf(scale) : 0;
            region.pitch.decayByKey = source == kKey ? Fixed(scale) / 1200 : region.pitch.decayByKey;
            break;
        case 0x30d:
            region.pitch.release = isPlain ? SecondsOf(scale) : region.pitch.release;
            break;
        case 0x30e:
            region.pitch.sustain = isPlain ? level : region.pitch.sustain;
            break;
        default:
            break;
        }
    }
}

// How the sound of a region changes over time. One without instructions of its own has those of its instrument.
struct Articulation
{
    Region values;
    bool exists = false;

    void Read(Bytes list)
    {
        ForEachChunk(list, [&](const Chunk& chunk) {
            if (chunk.name == MKTAG('a', 'r', 't', '1') || chunk.name == MKTAG('a', 'r', 't', '2'))
            {
                ReadConnections(chunk.content, values);
                exists = true;
            }
        });
    }

    void CopyTo(Region& region) const
    {
        region.volume = values.volume;
        region.pitch = values.pitch;
        region.pitchRange = values.pitchRange;
        region.waveFrequency = values.waveFrequency;
        region.waveDelay = values.waveDelay;
        region.vibrato = values.vibrato;
        region.vibratoByWheel = values.vibratoByWheel;
        region.tremolo = values.tremolo;
        region.tremoloByWheel = values.tremoloByWheel;
        region.pan = values.pan;
    }
};

bool IsArticulation(uint32_t name) noexcept
{
    return name == MKTAG('l', 'a', 'r', 't') || name == MKTAG('l', 'a', 'r', '2');
}

// Which key the samples belong to, how loud they are, and what is repeated.
void ReadSampleInfo(Bytes data, Region& region)
{
    constexpr size_t kSize = 20;
    constexpr size_t kLoop = 16;
    if (data.size() < kSize)
    {
        return;
    }
    const size_t header = AV_RL32(data.data());
    region.key = static_cast<float>(AV_RL16(data.data() + 4)) - static_cast<int16_t>(AV_RL16(data.data() + 6)) / 100.0f;
    region.gain = DecibelsOf(Signed32(data.data() + 8));
    region.loopStart = region.loopLength = 0;
    if (AV_RL32(data.data() + 16) > 0 && header <= data.size() && data.size() - header >= kLoop)
    {
        region.loopStart = AV_RL32(data.data() + header + 8);
        region.loopLength = AV_RL32(data.data() + header + 12);
    }
}

// The samples and what is said about them is in one place for all instruments.
class WavePool
{
public:
    explicit WavePool(std::deque<std::vector<int16_t>>& converted) : m_converted(converted) {}

    void Read(Bytes list)
    {
        const uint8_t* const beginning = list.data();
        ForEachChunk(list, [&](const Chunk& chunk) {
            if (chunk.name == MKTAG('w', 'a', 'v', 'e'))
            {
                constexpr ptrdiff_t kHeader = 12; // the places in the table are those of the lists, not their contents
                m_waves.emplace(chunk.content.data() - beginning - kHeader, ReadWave(chunk.content));
            }
        });
    }

    void ReadTable(Bytes table)
    {
        constexpr size_t kHeader = 8;
        if (table.size() >= kHeader)
        {
            m_table = table.subspan(std::min<size_t>(AV_RL32(table.data()), table.size()));
        }
    }

    // Null for a number that there is not.
    const Region* Find(size_t number) const
    {
        if (m_table.size() / 4 <= number)
        {
            return nullptr;
        }
        const auto wave = m_waves.find(static_cast<ptrdiff_t>(AV_RL32(m_table.data() + 4 * number)));
        return wave != m_waves.end() && !wave->second.samples.empty() ? &wave->second : nullptr;
    }

private:
    Region ReadWave(Bytes list)
    {
        Region wave;
        int bits = 0;
        bool isPlain = false;
        ForEachChunk(list, [&](const Chunk& chunk) {
            const Bytes data = chunk.content;
            if (chunk.name == MKTAG('f', 'm', 't', ' ') && data.size() >= 16)
            {
                constexpr int kPcm = 1;
                isPlain = AV_RL16(data.data()) == kPcm && AV_RL16(data.data() + 2) == 1;
                wave.rate = static_cast<float>(std::min<uint32_t>(AV_RL32(data.data() + 4), 192'000));
                bits = AV_RL16(data.data() + 14);
            }
            else if (chunk.name == MKTAG('d', 'a', 't', 'a') && isPlain)
            {
                wave.samples = ReadSamples(data, bits);
            }
            else if (chunk.name == MKTAG('w', 's', 'm', 'p'))
            {
                ReadSampleInfo(data, wave);
            }
        });
        return wave;
    }

    std::span<const int16_t> ReadSamples(Bytes data, int bits)
    {
        const bool isAligned = reinterpret_cast<uintptr_t>(data.data()) % alignof(int16_t) == 0;
        if (bits == 16 && isAligned)
        {
            return {reinterpret_cast<const int16_t*>(data.data()), data.size() / 2};
        }
        if (bits != 8)
        {
            return {};
        }
        std::vector<int16_t>& samples = m_converted.emplace_back(data.size());
        std::ranges::transform(data, samples.begin(),
                               [](uint8_t sample) { return static_cast<int16_t>((sample - 128) * 256); });
        return samples;
    }

    std::deque<std::vector<int16_t>>& m_converted;
    std::map<ptrdiff_t, Region> m_waves; // by their places
    Bytes m_table;
};

std::optional<Region> ReadRegion(Bytes list, const WavePool& waves, Articulation& articulation)
{
    Region region;
    std::optional<Region> info;
    const Region* wave = nullptr;
    ForEachChunk(list, [&](const Chunk& chunk) {
        const Bytes data = chunk.content;
        const auto key = [&](size_t place) {
            return static_cast<uint8_t>(std::min<int>(AV_RL16(data.data() + place), 127));
        };
        if (chunk.name == MKTAG('r', 'g', 'n', 'h') && data.size() >= 12)
        {
            region.lowestKey = key(0);
            region.highestKey = key(2);
            region.lowestVelocity = key(4);
            region.highestVelocity = key(6);
            region.canOverlap = (AV_RL16(data.data() + 8) & 1) != 0;
            region.group = AV_RL16(data.data() + 10);
        }
        else if (chunk.name == MKTAG('w', 's', 'm', 'p'))
        {
            ReadSampleInfo(data, info.emplace());
        }
        else if (chunk.name == MKTAG('w', 'l', 'n', 'k') && data.size() >= 12)
        {
            wave = waves.Find(AV_RL32(data.data() + 8));
        }
        else if (IsArticulation(chunk.name))
        {
            articulation.Read(data);
        }
    });
    if (!wave || wave->rate <= 0)
    {
        return std::nullopt;
    }
    const Region& sound = info ? *info : *wave;
    region.samples = wave->samples;
    region.rate = wave->rate;
    region.key = sound.key;
    region.gain = sound.gain;
    if (sound.loopLength > 0 && sound.loopStart < region.samples.size())
    {
        region.loopStart = sound.loopStart;
        region.loopLength =
            static_cast<uint32_t>(std::min<size_t>(sound.loopLength, region.samples.size() - sound.loopStart));
        region.samples = region.samples.first(size_t{region.loopStart} + region.loopLength);
    }
    return region;
}

Instrument ReadInstrument(Bytes list, const WavePool& waves)
{
    Instrument instrument;
    Articulation common;
    std::vector<Articulation> own;
    ForEachChunk(list, [&](const Chunk& chunk) {
        if (chunk.name == MKTAG('i', 'n', 's', 'h') && chunk.content.size() >= 12)
        {
            const uint32_t bank = AV_RL32(chunk.content.data() + 4);
            instrument.isDrums = (bank & 0x80000000) != 0;
            instrument.bank = static_cast<uint8_t>(bank >> 8 & 0x7f);
            instrument.program = static_cast<uint8_t>(AV_RL32(chunk.content.data() + 8) & 0x7f);
        }
        else if (chunk.name == MKTAG('l', 'r', 'g', 'n'))
        {
            ForEachChunk(chunk.content, [&](const Chunk& part) {
                Articulation articulation;
                if (const auto region = ReadRegion(part.content, waves, articulation))
                {
                    instrument.regions.push_back(*region);
                    own.push_back(articulation);
                }
            });
        }
        else if (IsArticulation(chunk.name))
        {
            common.Read(chunk.content);
        }
    });
    for (size_t i = 0; i < own.size(); ++i)
    {
        (own[i].exists ? own[i] : common).CopyTo(instrument.regions[i]);
    }
    return instrument;
}

// DirectMusic looks in the registry as well. An administrator can name another file there.
std::filesystem::path FindFile()
{
    wchar_t path[MAX_PATH]{};
    DWORD size = sizeof(path);
    const LSTATUS status = RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\DirectMusic", L"GMFilePath",
                                        RRF_RT_REG_SZ, nullptr, path, &size);
    std::error_code error;
    if (status == ERROR_SUCCESS && std::filesystem::exists(path, error))
    {
        return path;
    }
    THROW_LAST_ERROR_IF(GetSystemDirectoryW(path, MAX_PATH) == 0);
    return std::filesystem::path(path) / L"drivers" / L"gm.dls";
}

std::vector<uint8_t> ReadFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), !file);
    std::vector<uint8_t> data(static_cast<size_t>(file.tellg()));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_READ_FAULT), !file);
    return data;
}

} // namespace

SoundBank::SoundBank(std::vector<uint8_t> file) : m_file(std::move(file))
{
    WavePool waves(m_converted);
    Bytes instruments;
    ForEachChunk(m_file, [&](const Chunk& chunk) {
        if (chunk.name != MKTAG('D', 'L', 'S', ' '))
        {
            return;
        }
        ForEachChunk(chunk.content, [&](const Chunk& part) {
            switch (part.name)
            {
            case MKTAG('l', 'i', 'n', 's'):
                instruments = part.content;
                break;
            case MKTAG('p', 't', 'b', 'l'):
                waves.ReadTable(part.content);
                break;
            case MKTAG('w', 'v', 'p', 'l'):
                waves.Read(part.content);
                break;
            default:
                break;
            }
        });
    });
    ForEachChunk(instruments, [&](const Chunk& chunk) {
        if (chunk.name == MKTAG('i', 'n', 's', ' '))
        {
            m_instruments.push_back(ReadInstrument(chunk.content, waves));
        }
    });
    std::erase_if(m_instruments, [](const Instrument& instrument) { return instrument.regions.empty(); });
    THROW_HR_IF(MF_E_INVALID_FILE_FORMAT, m_instruments.empty());
}

std::shared_ptr<const SoundBank> SoundBank::OfWindows()
try
{
    static std::mutex s_mutex;
    static std::weak_ptr<const SoundBank> s_bank;
    const std::lock_guard lock(s_mutex);
    std::shared_ptr<const SoundBank> bank = s_bank.lock();
    if (!bank)
    {
        bank = std::make_shared<const SoundBank>(ReadFile(FindFile()));
        s_bank = bank;
    }
    return bank;
}
catch (...)
{
    LOG_CAUGHT_EXCEPTION();
    return nullptr;
}

const Instrument* SoundBank::Find(bool isDrums, uint8_t bank, uint8_t program) const noexcept
{
    const auto find = [&](int wantedBank, int wantedProgram) -> const Instrument* {
        const auto found = std::ranges::find_if(m_instruments, [&](const Instrument& instrument) {
            return instrument.isDrums == isDrums && instrument.bank == wantedBank &&
                   instrument.program == wantedProgram;
        });
        return found == m_instruments.end() ? nullptr : &*found;
    };
    // The sets of drums have numbers in steps of eight, with variations between them.
    for (const int wantedProgram : {int{program}, isDrums ? program & ~7 : int{program}, isDrums ? 0 : int{program}})
    {
        for (const int wantedBank : {int{bank}, 0})
        {
            if (const Instrument* instrument = find(wantedBank, wantedProgram))
            {
                return instrument;
            }
        }
    }
    return nullptr;
}

} // namespace lc
