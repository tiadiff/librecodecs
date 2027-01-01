#include "pch.h"

#include "common/unpack.h"

#include <zlib.h>

namespace lc
{

bool IsPacked(std::span<const uint8_t> file) noexcept
{
    return file.size() > 2 && file[0] == 0x1f && file[1] == 0x8b && file[2] == 8;
}

// Stops after so many bytes, which may be fewer than there are.
static std::vector<uint8_t> UnpackSome(std::span<const uint8_t> file, size_t most, bool isBare = false)
{
    constexpr size_t kPart = 1 << 20;
    std::vector<uint8_t> data;
    z_stream stream{};
    if ((!isBare && !IsPacked(file)) || inflateInit2(&stream, isBare ? -MAX_WBITS : 16 + MAX_WBITS) != Z_OK)
    {
        return data;
    }
    const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
    stream.next_in = const_cast<uint8_t*>(file.data());
    stream.avail_in = static_cast<uInt>(file.size());
    for (int result = Z_OK; result == Z_OK && data.size() < most;)
    {
        const size_t before = data.size();
        const size_t part = std::min(std::max(before, kPart), most - before);
        data.resize(before + part);
        stream.next_out = &data[before];
        stream.avail_out = static_cast<uInt>(part);
        result = inflate(&stream, Z_NO_FLUSH);
        data.resize(data.size() - stream.avail_out);
    }
    return data;
}

std::vector<uint8_t> Unpack(std::span<const uint8_t> file, size_t most)
{
    std::vector<uint8_t> data = UnpackSome(file, most + 1);
    return data.size() <= most ? std::move(data) : std::vector<uint8_t>();
}

std::vector<uint8_t> UnpackBare(std::span<const uint8_t> data, size_t most)
{
    std::vector<uint8_t> unpacked = UnpackSome(data, most + 1, true);
    return unpacked.size() <= most ? std::move(unpacked) : std::vector<uint8_t>();
}

std::vector<uint8_t> UnpackBeginning(std::span<const uint8_t> beginning, size_t count)
{
    return UnpackSome(beginning, count);
}

std::vector<uint8_t> FromBase64(std::string_view text)
{
    static constexpr uint8_t kNone = 0xff;
    static constexpr std::array<uint8_t, 256> kValues = [] {
        constexpr std::string_view kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::array<uint8_t, 256> values;
        values.fill(kNone);
        for (size_t i = 0; i < kLetters.size(); ++i)
        {
            values[static_cast<uint8_t>(kLetters[i])] = static_cast<uint8_t>(i);
        }
        return values;
    }();
    std::vector<uint8_t> data;
    data.reserve(text.size() / 4 * 3 + 2);
    uint32_t bits = 0;
    int count = 0;
    for (const char letter : text)
    {
        const uint8_t value = kValues[static_cast<uint8_t>(letter)];
        if (value == kNone)
        {
            continue;
        }
        bits = bits << 6 | value;
        count += 6;
        if (count >= 8)
        {
            count -= 8;
            data.push_back(static_cast<uint8_t>(bits >> count));
        }
    }
    return data;
}

} // namespace lc
