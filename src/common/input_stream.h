#pragma once

// Lets FFmpeg read from the streams of Windows.

#include "common/ffmpeg.h"

namespace lc
{

class InputStream
{
public:
    static std::unique_ptr<InputStream> Create(IMFByteStream* stream);
    static std::unique_ptr<InputStream> Create(IStream* stream);

    virtual ~InputStream();

    InputStream(const InputStream&) = delete;
    InputStream& operator=(const InputStream&) = delete;

    AVIOContext* Context() const noexcept { return m_context; }
    bool IsSeekable() const noexcept { return m_seekable; }

    // Looking around in something that is still on its way through the network takes long.
    bool IsSlow() const noexcept { return m_isSlow; }

    // Leaves out what is before a place, as if the file only began there. This gives a new context, so nobody may use
    // the old one any more.
    void StartAt(int64_t place);

protected:
    explicit InputStream(bool isSlow) noexcept : m_isSlow(isSlow) {}

    // To be called by the constructor of the derived class. A length of -1 means unknown.
    void Open(int64_t length, bool seekable);

    virtual HRESULT ReadBytes(uint8_t* buffer, ULONG size, ULONG* read) noexcept = 0;
    virtual HRESULT MoveTo(int64_t position) noexcept = 0;

private:
    static int Read(void* opaque, uint8_t* buffer, int size) noexcept;
    static int64_t Seek(void* opaque, int64_t offset, int whence) noexcept;
    void Close() noexcept;

    const bool m_isSlow;
    AVIOContext* m_context = nullptr;
    int64_t m_beginning = 0; // from where all positions are counted
    int64_t m_position = 0;
    int64_t m_length = -1;
    bool m_seekable = false;
    bool m_beyondEnd = false;
};

// A part of a file. It is shorter if the file ends before, and empty if it would begin behind the end.
std::vector<uint8_t> ReadPart(AVIOContext* file, int64_t place, int64_t length);

// The first bytes of a file, or everything if it is not longer than decoders allow.
PacketPtr ReadBeginning(InputStream& stream, int64_t most);
PacketPtr ReadWhole(InputStream& stream);

// Opens a container. Throws MF_E_UNSUPPORTED_BYTESTREAM_TYPE when the format is not known.
struct CloseInput
{
    void operator()(AVFormatContext* context) const noexcept { avformat_close_input(&context); }
};
using FormatContextPtr = std::unique_ptr<AVFormatContext, CloseInput>;
FormatContextPtr OpenContainer(InputStream& stream, const wchar_t* name);

} // namespace lc
