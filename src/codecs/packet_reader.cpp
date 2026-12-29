#include "pch.h"

#include "codecs/packet_reader.h"
#include "common/guids.h"

namespace lc
{
namespace
{

constexpr AVPacketSideDataType kSideData[] = {AV_PKT_DATA_PALETTE, AV_PKT_DATA_NEW_EXTRADATA, AV_PKT_DATA_PARAM_CHANGE};

struct SideDataHeader
{
    uint32_t type = 0;
    uint32_t size = 0;
};

void AddSideData(AVPacket& packet, AVPacketSideDataType type, std::span<const uint8_t> data)
{
    uint8_t* target = av_packet_new_side_data(&packet, type, data.size());
    THROW_IF_NULL_ALLOC(target);
    std::ranges::copy(data, target);
}

void ReadSideData(IMFSample* sample, AVPacket& packet)
{
    if (MFGetAttributeUINT32(sample, SAMPLE_IS_HIDDEN, FALSE))
    {
        packet.flags |= AV_PKT_FLAG_DISCARD;
    }
    wil::unique_cotaskmem_ptr<uint8_t[]> blob;
    UINT32 size = 0;
    if (FAILED(sample->GetAllocatedBlob(SAMPLE_SIDE_DATA, wil::out_param_ptr<UINT8**>(blob), &size)))
    {
        return;
    }
    std::span<const uint8_t> rest(blob.get(), size);
    SideDataHeader header;
    while (rest.size() > sizeof(header))
    {
        memcpy(&header, rest.data(), sizeof(header));
        rest = rest.subspan(sizeof(header));
        const auto type = static_cast<AVPacketSideDataType>(header.type);
        if (header.size > rest.size() || std::ranges::find(kSideData, type) == std::end(kSideData))
        {
            return;
        }
        AddSideData(packet, type, rest.first(header.size));
        rest = rest.subspan(header.size);
    }
}

struct SampleTimes
{
    int64_t pts = AV_NOPTS_VALUE;
    int64_t dts = AV_NOPTS_VALUE;
    int64_t duration = 0;
};

SampleTimes ReadTimes(IMFSample* sample)
{
    SampleTimes times;
    LONGLONG value = 0;
    if (sample->GetSampleTime(&value) == S_OK)
    {
        times.pts = value;
    }
    UINT64 decodeTime = 0;
    if (SUCCEEDED(sample->GetUINT64(MFSampleExtension_DecodeTimestamp, &decodeTime)))
    {
        times.dts = static_cast<int64_t>(decodeTime);
    }
    else
    {
        // AVI has no presentation times, so its source delivers decoding times instead. FFmpeg compares
        // both series and falls back to the second one when the first runs backwards; giving it the same
        // value twice lets it recognise that case.
        times.dts = times.pts;
    }
    // The TS source of Windows reports a duration of one tick when it does not know it.
    if (sample->GetSampleDuration(&value) == S_OK && value > 1)
    {
        times.duration = value;
    }
    return times;
}

// Pieces of DTS on a DVD begin with the number of their stream, how many frames start in them, and where the first of
// them does, counted from the last of these four bytes. For other formats, the source of Windows removes that. For DTS
// it does not, and the bytes would spoil every frame that is spread over two pieces.
constexpr int kDvdHeaderSize = 4;

bool HasDvdHeader(std::span<const uint8_t> data) noexcept
{
    return data.size() > kDvdHeaderSize && (data[0] & 0xf8) == 0x88;
}

// The same, but sure enough to rely on it from then on.
bool HasDvdHeaderBeforeFrame(std::span<const uint8_t> data) noexcept
{
    constexpr uint8_t kFrameStart[] = {0x7f, 0xfe, 0x80, 0x01};
    if (!HasDvdHeader(data))
    {
        return false;
    }
    const size_t frame = kDvdHeaderSize - 1 + (size_t{data[2]} << 8 | data[3]);
    return frame + std::size(kFrameStart) <= data.size() &&
           std::ranges::equal(data.subspan(frame, std::size(kFrameStart)), kFrameStart);
}

void CopySample(IMFSample* sample, uint8_t* target, DWORD capacity)
{
    DWORD count = 0;
    THROW_IF_FAILED(sample->GetBufferCount(&count));
    for (DWORD i = 0; i < count; ++i)
    {
        wil::com_ptr<IMFMediaBuffer> buffer;
        THROW_IF_FAILED(sample->GetBufferByIndex(i, &buffer));
        BYTE* data = nullptr;
        DWORD length = 0;
        THROW_IF_FAILED(buffer->Lock(&data, nullptr, &length));
        const auto unlock = wil::scope_exit([&] { buffer->Unlock(); });
        THROW_HR_IF(E_UNEXPECTED, length > capacity);
        memcpy(target, data, length);
        target += length;
        capacity -= length;
    }
}

} // namespace

void WriteSideData(const AVPacket& packet, IMFSample* sample)
{
    std::vector<uint8_t> blob;
    for (const AVPacketSideDataType type : kSideData)
    {
        size_t size = 0;
        if (const uint8_t* data = av_packet_get_side_data(&packet, type, &size))
        {
            const SideDataHeader header{static_cast<uint32_t>(type), static_cast<uint32_t>(size)};
            const auto* bytes = reinterpret_cast<const uint8_t*>(&header);
            blob.insert(blob.end(), bytes, bytes + sizeof(header));
            blob.insert(blob.end(), data, data + size);
        }
    }
    if (!blob.empty())
    {
        THROW_IF_FAILED(sample->SetBlob(SAMPLE_SIDE_DATA, blob.data(), static_cast<UINT32>(blob.size())));
    }
    if ((packet.flags & AV_PKT_FLAG_DISCARD) != 0)
    {
        THROW_IF_FAILED(sample->SetUINT32(SAMPLE_IS_HIDDEN, TRUE));
    }
}

PacketReader::PacketReader(const StreamFormat& format) : m_format(format)
{
    if (format.framing == Framing::Stream)
    {
        Reset();
        THROW_HR_IF_NULL(MF_E_INVALIDMEDIATYPE, m_parser.get());
    }
}

void PacketReader::Reset()
{
    m_endOfInput = AV_NOPTS_VALUE;
    if (m_format.framing != Framing::Stream)
    {
        return;
    }
    m_parserContext.reset(avcodec_alloc_context3(nullptr));
    THROW_IF_NULL_ALLOC(m_parserContext.get());
    m_parserContext->codec_type = m_format.codec->kind == MediaKind::Video ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_AUDIO;
    m_parserContext->codec_id = m_format.codec->avCodecId;
    ApplyStreamFormat(m_format, *m_parserContext);
    m_parser.reset(av_parser_init(m_format.codec->avCodecId));
}

// Whether a sample comes right after the one before, and its time is only the result of a calculation.
bool PacketReader::FollowsWithoutTime(IMFSample* sample)
{
    LONGLONG time = 0;
    LONGLONG duration = 0;
    if (!m_format.hasCalculatedTimes || FAILED(sample->GetSampleTime(&time)) ||
        FAILED(sample->GetSampleDuration(&duration)))
    {
        m_endOfInput = AV_NOPTS_VALUE;
        return false;
    }
    constexpr int64_t kRounding = kTicksPerSecond / 1000;
    const bool follows = m_endOfInput != AV_NOPTS_VALUE && std::abs(time - m_endOfInput) <= kRounding;
    m_endOfInput = time + duration;
    return follows;
}

void PacketReader::Read(IMFSample* sample, std::deque<PacketPtr>& packets)
{
    DWORD size = 0;
    THROW_IF_FAILED(sample->GetTotalLength(&size));
    if (size == 0)
    {
        return;
    }
    THROW_HR_IF(MF_E_INVALID_STREAM_DATA, size > INT_MAX / 2);
    const SampleTimes times = FollowsWithoutTime(sample) ? SampleTimes{} : ReadTimes(sample);

    if (!m_parser)
    {
        PacketPtr packet = AllocatePacket();
        const std::vector<uint8_t>& header = m_format.packetHeader;
        ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(header.size() + size)));
        std::ranges::copy(header, packet->data);
        CopySample(sample, packet->data + header.size(), size);
        packet->pts = times.pts;
        packet->dts = times.dts;
        packet->duration = times.duration;
        if (MFGetAttributeUINT32(sample, MFSampleExtension_CleanPoint, FALSE))
        {
            packet->flags |= AV_PKT_FLAG_KEY;
        }
        ReadSideData(sample, *packet);
        size_t paletteSize = 0;
        if (const uint8_t* palette = av_packet_get_side_data(packet.get(), AV_PKT_DATA_PALETTE, &paletteSize))
        {
            // These colours are valid until there are others, whatever the type of the stream says.
            m_format.palette.resize(AVPALETTE_COUNT);
            memcpy(m_format.palette.data(), palette, std::min<size_t>(paletteSize, AVPALETTE_SIZE));
        }
        else if (!m_format.palette.empty())
        {
            AddSideData(*packet, AV_PKT_DATA_PALETTE,
                        {reinterpret_cast<const uint8_t*>(m_format.palette.data()), AVPALETTE_SIZE});
        }
        packets.push_back(std::move(packet));
        return;
    }

    m_buffer.assign(size + AV_INPUT_BUFFER_PADDING_SIZE, 0);
    CopySample(sample, m_buffer.data(), size);
    const std::span<const uint8_t> data(m_buffer.data(), size);
    m_isFromDvd = m_isFromDvd || (m_format.codec->avCodecId == AV_CODEC_ID_DTS && HasDvdHeaderBeforeFrame(data));
    const int skipped = m_isFromDvd && HasDvdHeader(data) ? kDvdHeaderSize : 0;
    Parse(m_buffer.data() + skipped, static_cast<int>(size) - skipped, times.pts, times.dts, packets);
}

void PacketReader::Finish(std::deque<PacketPtr>& packets)
{
    if (m_parser)
    {
        Parse(nullptr, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, packets);
        Reset();
    }
}

void PacketReader::Parse(const uint8_t* data, int size, int64_t pts, int64_t dts, std::deque<PacketPtr>& packets)
{
    // A parser that has just found its bearings takes nothing and wants to see the same data again.
    constexpr int kMaxIdleCalls = 4;
    const bool flushing = size == 0;
    int idleCalls = 0;
    int unitSize = 0;
    do
    {
        uint8_t* unit = nullptr;
        const int consumed =
            av_parser_parse2(m_parser.get(), m_parserContext.get(), &unit, &unitSize, data, size, pts, dts, 0);
        THROW_HR_IF(MF_E_INVALID_STREAM_DATA, consumed < 0 || consumed > size);
        if (data)
        {
            data += consumed;
        }
        size -= consumed;
        // A timestamp belongs to the first frame that starts in the sample.
        pts = AV_NOPTS_VALUE;
        dts = AV_NOPTS_VALUE;

        if (unitSize > 0)
        {
            PacketPtr packet = AllocatePacket();
            ThrowIfAvFailed(av_new_packet(packet.get(), unitSize));
            memcpy(packet->data, unit, unitSize);
            packet->pts = m_parser->pts;
            packet->dts = m_parser->dts;
            if (m_parser->key_frame == 1 || m_parser->pict_type == AV_PICTURE_TYPE_I)
            {
                packet->flags |= AV_PKT_FLAG_KEY;
            }
            packets.push_back(std::move(packet));
        }
        idleCalls = unitSize > 0 || consumed > 0 ? 0 : idleCalls + 1;
    } while (flushing ? unitSize > 0 : size > 0 && idleCalls <= kMaxIdleCalls);
}

} // namespace lc
