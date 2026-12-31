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
static std::vector<uint8_t> UnpackSome(std::span<const uint8_t> file, size_t most)
{
    constexpr size_t kPart = 1 << 20;
    std::vector<uint8_t> data;
    z_stream stream{};
    if (!IsPacked(file) || inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK)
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

std::vector<uint8_t> UnpackBeginning(std::span<const uint8_t> beginning, size_t count)
{
    return UnpackSome(beginning, count);
}

} // namespace lc
