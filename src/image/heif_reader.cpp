#include "pch.h"

#include "image/heif_reader.h"
#include "common/log.h"

#include <atomic>
#include <thread>

#include <wincodec.h>

namespace lc
{
namespace
{

// Phones store photos as dozens of small pictures; more threads than this do not make them faster.
constexpr size_t kMaxThreads = 8;

// Decodes pictures that do not depend on each other, one after the other.
class TileDecoder
{
public:
    explicit TileDecoder(int threads) : m_threads(threads) {}

    // Returns null when the data is damaged.
    FramePtr Decode(const AVCodecParameters& parameters, const AVPacket& packet)
    {
        if (!m_context || !IsConfiguredFor(parameters))
        {
            Open(parameters);
        }
        else
        {
            avcodec_flush_buffers(m_context.get());
        }
        FramePtr frame = AllocateFrame();
        if (avcodec_send_packet(m_context.get(), &packet) < 0 || avcodec_send_packet(m_context.get(), nullptr) < 0 ||
            avcodec_receive_frame(m_context.get(), frame.get()) < 0)
        {
            return nullptr;
        }
        return frame;
    }

private:
    bool IsConfiguredFor(const AVCodecParameters& parameters) const noexcept
    {
        return m_context->codec_id == parameters.codec_id && m_context->extradata_size == parameters.extradata_size &&
               (parameters.extradata_size == 0 ||
                memcmp(m_context->extradata, parameters.extradata, parameters.extradata_size) == 0);
    }

    void Open(const AVCodecParameters& parameters)
    {
        const AVCodec* codec = parameters.codec_id == AV_CODEC_ID_AV1 ? avcodec_find_decoder_by_name("libdav1d")
                                                                      : avcodec_find_decoder(parameters.codec_id);
        THROW_HR_IF_NULL(WINCODEC_ERR_UNSUPPORTEDOPERATION, codec);
        m_context.reset(avcodec_alloc_context3(codec));
        THROW_IF_NULL_ALLOC(m_context.get());
        ThrowIfAvFailed(avcodec_parameters_to_context(m_context.get(), &parameters));
        m_context->thread_count = m_threads;
        m_context->thread_type = FF_THREAD_SLICE;
        ThrowIfAvFailed(avcodec_open2(m_context.get(), codec, nullptr));
    }

    CodecContextPtr m_context;
    int m_threads;
};

// Copies a tile to its place, without the parts that lie outside of the picture.
void PlaceTile(const AVFrame& tile, AVFrame& canvas, int left, int top)
{
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(canvas.format));
    if (!descriptor || left < 0 || top < 0 || left >= canvas.width || top >= canvas.height ||
        tile.format != canvas.format)
    {
        return;
    }
    const int width = std::min(tile.width, canvas.width - left);
    const int height = std::min(tile.height, canvas.height - top);
    for (int plane = 0; plane < av_pix_fmt_count_planes(static_cast<AVPixelFormat>(canvas.format)); ++plane)
    {
        const bool isChroma = plane == 1 || plane == 2;
        const int shiftX = isChroma ? descriptor->log2_chroma_w : 0;
        const int shiftY = isChroma ? descriptor->log2_chroma_h : 0;
        const int step = descriptor->comp[plane].step;
        const ptrdiff_t offset = ptrdiff_t{top >> shiftY} * canvas.linesize[plane] + ptrdiff_t{left >> shiftX} * step;
        av_image_copy_plane(canvas.data[plane] + offset, canvas.linesize[plane], tile.data[plane], tile.linesize[plane],
                            AV_CEIL_RSHIFT(width, shiftX) * step, AV_CEIL_RSHIFT(height, shiftY));
    }
}

} // namespace

bool IsHeif(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    return text.size() >= 12 && text.substr(4, 4) == "ftyp" &&
           std::ranges::find(kHeifBrands, text.substr(8, 4)) != std::ranges::end(kHeifBrands);
}

HeifReader::Item HeifReader::ResolveEntry(const AVStreamGroupEntry& entry) noexcept
{
    return entry.type == AV_STREAM_GROUP_ENTRY_STREAM ? Item{.stream = entry.stream}
                                                      : ResolveGroup(*entry.stream_group);
}

HeifReader::Item HeifReader::ResolveGroup(const AVStreamGroup& group) noexcept
{
    if (group.type == AV_STREAM_GROUP_PARAMS_TILE_GRID)
    {
        return {.grid = &group};
    }
    // Groups that add something to an image (HDR gain, opacity) start with the image itself.
    const bool isLayered = group.type == AV_STREAM_GROUP_PARAMS_GAIN_MAP || group.type == AV_STREAM_GROUP_PARAMS_ALPHA;
    return isLayered && group.nb_entries > 0 ? ResolveEntry(*group.entries[0]) : Item{};
}

HeifReader::Item HeifReader::FindPrimary() const noexcept
{
    for (unsigned i = 0; i < m_context->nb_stream_groups; ++i)
    {
        const AVStreamGroup& group = *m_context->stream_groups[i];
        if (group.disposition & AV_DISPOSITION_DEFAULT)
        {
            if (const Item item = ResolveGroup(group); item.IsValid())
            {
                return item;
            }
        }
    }
    const AVStream* best = nullptr;
    for (unsigned i = 0; i < m_context->nb_streams; ++i)
    {
        const AVStream* stream = m_context->streams[i];
        if (stream->codecpar->codec_type != AVMEDIA_TYPE_VIDEO || (stream->disposition & AV_DISPOSITION_DEPENDENT))
        {
            continue;
        }
        if (stream->disposition & AV_DISPOSITION_DEFAULT)
        {
            return {.stream = stream};
        }
        if (!best || stream->codecpar->width > best->codecpar->width)
        {
            best = stream;
        }
    }
    return {.stream = best};
}

HeifReader::Item HeifReader::FindAlpha(const Item& primary) const noexcept
{
    for (unsigned i = 0; i < m_context->nb_stream_groups; ++i)
    {
        const AVStreamGroup& group = *m_context->stream_groups[i];
        if (group.type == AV_STREAM_GROUP_PARAMS_ALPHA && group.nb_entries == 2 &&
            ResolveEntry(*group.entries[0]) == primary)
        {
            return ResolveEntry(*group.entries[1]);
        }
    }
    return {};
}

void HeifReader::ReadSideData(const AVPacketSideData* data, int count)
{
    for (const AVPacketSideData& side : std::span(data, static_cast<size_t>(std::max(count, 0))))
    {
        switch (side.type)
        {
        case AV_PKT_DATA_ICC_PROFILE:
            m_iccProfile.assign(side.data, side.data + side.size);
            break;
        case AV_PKT_DATA_EXIF:
            m_exif.assign(side.data, side.data + side.size);
            break;
        case AV_PKT_DATA_DISPLAYMATRIX:
            m_orientation = Orientation::FromDisplayMatrix(
                {reinterpret_cast<const int32_t*>(side.data), side.size / sizeof(int32_t)});
            break;
        default:
            break;
        }
    }
}

HeifReader::HeifReader(std::unique_ptr<InputStream> input)
    : m_input(std::move(input)), m_context(OpenContainer(*m_input, L"image.heic"))
{
    m_primary = FindPrimary();
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !m_primary.IsValid());
    m_alpha = FindAlpha(m_primary);
    if (m_primary.grid)
    {
        const AVStreamGroupTileGrid& grid = *m_primary.grid->params.tile_grid;
        m_width = grid.width;
        m_height = grid.height;
        ReadSideData(m_primary.grid->coded_side_data, m_primary.grid->nb_coded_side_data);
    }
    else
    {
        const AVCodecParameters& parameters = *m_primary.stream->codecpar;
        m_width = parameters.width;
        m_height = parameters.height;
        ReadSideData(parameters.coded_side_data, parameters.nb_coded_side_data);
    }
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, av_image_check_size(m_width, m_height, 0, nullptr) < 0);
}

std::vector<const AVStream*> HeifReader::StreamsOf(const Item& item) const
{
    if (!item.grid)
    {
        return {item.stream};
    }
    const AVStreamGroupTileGrid& grid = *item.grid->params.tile_grid;
    std::vector<const AVStream*> streams;
    for (unsigned i = 0; i < grid.nb_tiles; ++i)
    {
        const unsigned index = grid.offsets[i].idx;
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                    index >= item.grid->nb_entries || item.grid->entries[index]->type != AV_STREAM_GROUP_ENTRY_STREAM);
        streams.push_back(item.grid->entries[index]->stream);
    }
    return streams;
}

void HeifReader::ReadPackets()
{
    m_packets.clear();
    m_packets.resize(m_context->nb_streams);
    size_t missing = 0;
    for (const Item& item : {m_primary, m_alpha})
    {
        if (item.IsValid())
        {
            for (const AVStream* stream : StreamsOf(item))
            {
                AVDiscard& discard = m_context->streams[stream->index]->discard;
                // The first pass over the streams marks the ones that are needed.
                if (discard != AVDISCARD_NONE)
                {
                    discard = AVDISCARD_NONE;
                    ++missing;
                }
            }
        }
    }
    for (unsigned i = 0; i < m_context->nb_streams; ++i)
    {
        AVStream& stream = *m_context->streams[i];
        stream.discard = stream.discard == AVDISCARD_NONE ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    }

    PacketPtr packet = AllocatePacket();
    while (missing > 0 && av_read_frame(m_context.get(), packet.get()) >= 0)
    {
        const auto index = static_cast<size_t>(packet->stream_index);
        // A file that only pretends to be a picture may turn out to have more streams while it is read.
        const bool isWanted =
            index < m_packets.size() && !m_packets[index] && m_context->streams[index]->discard == AVDISCARD_DEFAULT;
        if (isWanted)
        {
            m_packets[index] = std::exchange(packet, AllocatePacket());
            --missing;
        }
        else
        {
            av_packet_unref(packet.get());
        }
    }
}

std::vector<FramePtr> HeifReader::DecodeStreams(const std::vector<const AVStream*>& streams) const
{
    std::vector<FramePtr> frames(streams.size());
    const size_t processors = std::max(1u, std::thread::hardware_concurrency());
    const size_t workers = std::min({streams.size(), processors, kMaxThreads});
    std::atomic<size_t> next{0};
    std::atomic<HRESULT> failure{S_OK};
    const auto work = [&] {
        try
        {
            TileDecoder decoder(streams.size() == 1 ? static_cast<int>(std::min(processors, kMaxThreads)) : 1);
            for (size_t i = next++; i < streams.size(); i = next++)
            {
                if (const PacketPtr& packet = m_packets[streams[i]->index])
                {
                    frames[i] = decoder.Decode(*streams[i]->codecpar, *packet);
                }
            }
        }
        catch (...)
        {
            failure = wil::ResultFromCaughtException();
        }
    };
    {
        std::vector<std::jthread> threads;
        for (size_t i = 1; i < workers; ++i)
        {
            threads.emplace_back(work);
        }
        work();
    }
    if (std::ranges::none_of(frames, [](const FramePtr& frame) { return frame != nullptr; }))
    {
        THROW_IF_FAILED(failure.load());
        THROW_HR(WINCODEC_ERR_BADIMAGE);
    }
    return frames;
}

FramePtr HeifReader::DecodeItem(const Item& item) const
{
    std::vector<FramePtr> frames = DecodeStreams(StreamsOf(item));
    if (!item.grid)
    {
        return std::move(frames[0]);
    }

    const AVStreamGroupTileGrid& grid = *item.grid->params.tile_grid;
    const AVFrame& model = **std::ranges::find_if(frames, [](const FramePtr& frame) { return frame != nullptr; });
    FramePtr canvas = AllocateFrame();
    ThrowIfAvFailed(av_frame_copy_props(canvas.get(), &model));
    canvas->format = model.format;
    canvas->width = grid.coded_width;
    canvas->height = grid.coded_height;
    ThrowIfAvFailed(av_frame_get_buffer(canvas.get(), 0));
    const ptrdiff_t strides[4] = {canvas->linesize[0], canvas->linesize[1], canvas->linesize[2], canvas->linesize[3]};
    av_image_fill_black(canvas->data, strides, static_cast<AVPixelFormat>(canvas->format), canvas->color_range,
                        canvas->width, canvas->height);
    for (size_t i = 0; i < frames.size(); ++i)
    {
        if (frames[i])
        {
            PlaceTile(*frames[i], *canvas, grid.offsets[i].horizontal, grid.offsets[i].vertical);
        }
    }
    canvas->crop_left = grid.horizontal_offset;
    canvas->crop_top = grid.vertical_offset;
    canvas->crop_right = grid.coded_width - grid.horizontal_offset - grid.width;
    canvas->crop_bottom = grid.coded_height - grid.vertical_offset - grid.height;
    ThrowIfAvFailed(av_frame_apply_cropping(canvas.get(), AV_FRAME_CROP_UNALIGNED));
    return canvas;
}

Picture HeifReader::Decode(int maxSize)
{
    if (m_packets.empty())
    {
        ReadPackets();
    }
    FramePtr frame = DecodeItem(m_primary);
    FramePtr alpha = m_alpha.IsValid() ? DecodeItem(m_alpha) : nullptr;

    // The size was announced before, so it has to be right even if the coded picture has some padding.
    frame->width = std::min(frame->width, m_width);
    frame->height = std::min(frame->height, m_height);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, frame->width != m_width || frame->height != m_height);
    return RenderPicture(*frame, {.orientation = m_orientation,
                                  .alpha = alpha.get(),
                                  .maxSize = maxSize,
                                  .isStillImage = true,
                                  .hasProfile = !m_iccProfile.empty()});
}

} // namespace lc
