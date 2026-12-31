#include "pch.h"

#include "common/input_stream.h"

namespace lc
{
namespace
{

constexpr int kBufferSize = 64 * 1024;

// Enough to recognise the streams of broadcasts, which start in the middle of everything.
constexpr int64_t kAnalyzeMicroseconds = 5'000'000;

DWORD CapabilitiesOf(IMFByteStream* stream)
{
    DWORD capabilities = 0;
    THROW_IF_FAILED(stream->GetCapabilities(&capabilities));
    return capabilities;
}

class MediaFoundationInput final : public InputStream
{
public:
    explicit MediaFoundationInput(IMFByteStream* stream)
        : InputStream((CapabilitiesOf(stream) & kSlow) != 0), m_stream(stream)
    {
        const DWORD capabilities = CapabilitiesOf(stream);
        THROW_HR_IF(MF_E_UNSUPPORTED_BYTESTREAM_TYPE, (capabilities & MFBYTESTREAM_IS_READABLE) == 0);
        const bool seekable = (capabilities & MFBYTESTREAM_IS_SEEKABLE) != 0;
        if (seekable)
        {
            // Another handler may have looked at the stream before.
            THROW_IF_FAILED(stream->SetCurrentPosition(0));
        }
        QWORD length = 0;
        const bool known = SUCCEEDED(stream->GetLength(&length)) && length != static_cast<QWORD>(-1);
        Open(known ? static_cast<int64_t>(length) : -1, seekable);
    }

private:
    static constexpr DWORD kSlow =
        MFBYTESTREAM_IS_REMOTE | MFBYTESTREAM_IS_PARTIALLY_DOWNLOADED | MFBYTESTREAM_HAS_SLOW_SEEK;

    HRESULT ReadBytes(uint8_t* buffer, ULONG size, ULONG* read) noexcept override
    {
        return m_stream->Read(buffer, size, read);
    }
    HRESULT MoveTo(int64_t position) noexcept override
    {
        return m_stream->SetCurrentPosition(static_cast<QWORD>(position));
    }

    const wil::com_ptr<IMFByteStream> m_stream;
};

class ComInput final : public InputStream
{
public:
    explicit ComInput(IStream* stream) : InputStream(false), m_stream(stream)
    {
        STATSTG status{};
        THROW_IF_FAILED(stream->Stat(&status, STATFLAG_NONAME));
        THROW_IF_FAILED(MoveTo(0));
        Open(static_cast<int64_t>(status.cbSize.QuadPart), true);
    }

private:
    HRESULT ReadBytes(uint8_t* buffer, ULONG size, ULONG* read) noexcept override
    {
        return m_stream->Read(buffer, size, read);
    }
    HRESULT MoveTo(int64_t position) noexcept override
    {
        LARGE_INTEGER offset{};
        offset.QuadPart = position;
        return m_stream->Seek(offset, STREAM_SEEK_SET, nullptr);
    }

    const wil::com_ptr<IStream> m_stream;
};

std::string AsciiFileName(const wchar_t* url)
{
    std::wstring_view name = url ? url : L"";
    if (const size_t end = name.find_first_of(L"?#"); end != name.npos)
    {
        name = name.substr(0, end);
    }
    if (const size_t slash = name.find_last_of(L"/\\"); slash != name.npos)
    {
        name = name.substr(slash + 1);
    }
    std::string result;
    for (const wchar_t character : name)
    {
        result += character < 128 ? static_cast<char>(character) : '_';
    }
    return result;
}

} // namespace

std::unique_ptr<InputStream> InputStream::Create(IMFByteStream* stream)
{
    return std::make_unique<MediaFoundationInput>(stream);
}

std::unique_ptr<InputStream> InputStream::Create(IStream* stream)
{
    return std::make_unique<ComInput>(stream);
}

InputStream::~InputStream()
{
    Close();
}

void InputStream::Close() noexcept
{
    if (m_context)
    {
        av_freep(&m_context->buffer); // FFmpeg may have replaced the one we allocated
        avio_context_free(&m_context);
    }
}

void InputStream::StartAt(int64_t place)
{
    THROW_IF_FAILED(MoveTo(m_beginning + place));
    m_beginning += place;
    m_position = 0;
    m_beyondEnd = false;
    Close();
    Open(m_length >= 0 ? m_length - place : -1, m_seekable);
}

void InputStream::Open(int64_t length, bool seekable)
{
    m_length = length;
    m_seekable = seekable;
    auto* buffer = static_cast<uint8_t*>(av_malloc(kBufferSize));
    THROW_IF_NULL_ALLOC(buffer);
    m_context = avio_alloc_context(buffer, kBufferSize, 0, this, &InputStream::Read, nullptr, &InputStream::Seek);
    if (!m_context)
    {
        av_free(buffer);
        THROW_HR(E_OUTOFMEMORY);
    }
    m_context->seekable = seekable ? AVIO_SEEKABLE_NORMAL : 0;
}

int InputStream::Read(void* opaque, uint8_t* buffer, int size) noexcept
{
    auto* self = static_cast<InputStream*>(opaque);
    ULONG read = 0;
    if (!self->m_beyondEnd && FAILED(self->ReadBytes(buffer, static_cast<ULONG>(size), &read)))
    {
        return AVERROR(EIO);
    }
    if (read == 0)
    {
        return AVERROR_EOF;
    }
    self->m_position += read;
    return static_cast<int>(read);
}

int64_t InputStream::Seek(void* opaque, int64_t offset, int whence) noexcept
{
    auto* self = static_cast<InputStream*>(opaque);
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE)
    {
        return self->m_length >= 0 ? self->m_length : AVERROR(ENOSYS);
    }
    if (!self->m_seekable)
    {
        return AVERROR(ENOSYS);
    }
    int64_t target = offset;
    if (whence == SEEK_CUR)
    {
        target += self->m_position;
    }
    else if (whence == SEEK_END)
    {
        if (self->m_length < 0)
        {
            return AVERROR(ENOSYS);
        }
        target += self->m_length;
    }
    // Damaged files point anywhere. What a stream does beyond its end depends on its kind: the ones in memory
    // start over after 4 GiB, which looks like a file without an end. So such a position is only remembered.
    const bool beyondEnd = self->m_length >= 0 && target > self->m_length;
    if (target < 0 || (!beyondEnd && FAILED(self->MoveTo(self->m_beginning + target))))
    {
        return AVERROR(EINVAL);
    }
    self->m_beyondEnd = beyondEnd;
    self->m_position = target;
    return target;
}

std::vector<uint8_t> ReadPart(AVIOContext* file, int64_t place, int64_t length)
{
    constexpr int64_t kMost = 1024 * 1024 * 1024;
    const int64_t size = avio_size(file);
    if (place < 0 || place >= size || length <= 0 || avio_seek(file, place, SEEK_SET) < 0)
    {
        return {};
    }
    std::vector<uint8_t> data(static_cast<size_t>(std::min({length, size - place, kMost})));
    data.resize(static_cast<size_t>(std::max(avio_read(file, data.data(), static_cast<int>(data.size())), 0)));
    return data;
}

PacketPtr ReadBeginning(InputStream& stream, int64_t most)
{
    AVIOContext* file = stream.Context();
    const int64_t size = std::min(avio_size(file), most);
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), size > INT_MAX - AV_INPUT_BUFFER_PADDING_SIZE);
    THROW_HR_IF(MF_E_INVALID_FILE_FORMAT, size <= 0 || avio_seek(file, 0, SEEK_SET) < 0);
    PacketPtr packet = AllocatePacket();
    ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(size)));
    const int read = ThrowIfAvFailed(avio_read(file, packet->data, packet->size));
    av_shrink_packet(packet.get(), read);
    return packet;
}

PacketPtr ReadWhole(InputStream& stream)
{
    return ReadBeginning(stream, INT64_MAX);
}

FormatContextPtr OpenContainer(InputStream& stream, const wchar_t* name)
{
    RedirectFFmpegLog();
    AVFormatContext* context = avformat_alloc_context();
    THROW_IF_NULL_ALLOC(context);
    context->pb = stream.Context();
    // When a file is opened once more, its last reader may have left something here that goes on calculating a checksum
    // of a buffer that is not there any more. The one for MP3 does.
    context->pb->update_checksum = nullptr;
    context->flags |= AVFMT_FLAG_CUSTOM_IO;
    context->max_analyze_duration = kAnalyzeMicroseconds;

    // Some formats are only recognised together with their file name extension.
    const std::string fileName = AsciiFileName(name);
    const int result =
        avformat_open_input(&context, fileName.c_str(), nullptr, nullptr); // frees the context on failure
    THROW_HR_IF(E_OUTOFMEMORY, result == AVERROR(ENOMEM));
    THROW_HR_IF_MSG(MF_E_UNSUPPORTED_BYTESTREAM_TYPE, result < 0, "%hs is not a known format", fileName.c_str());
    return FormatContextPtr(context);
}

} // namespace lc
