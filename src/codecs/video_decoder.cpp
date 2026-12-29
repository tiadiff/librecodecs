#include "pch.h"

#include "codecs/video_decoder.h"
#include "codecs/temporal_layer.h"
#include "common/log.h"

#include <thread>

namespace lc
{
namespace
{

// Surfaces beyond those the codec needs for prediction: frames waiting in our queue. FFmpeg adds three itself.
constexpr int kExtraSurfaces = 1;

// Errors in a row after which GPU decoding is given up.
constexpr int kMaxGpuErrors = 30;

// What FFmpeg says when the driver does not take a picture, for example because it has too much data. The picture comes
// out all the same, with whatever was in its memory.
constexpr int kDriverError = AVERROR(EPERM);

// The same for a film that uses more pictures at the same time than it has announced.
constexpr int kNoSurface = AVERROR(ENOMEM);

// Up to this size, the CPU is fast enough for everything, and another graphics card does not have to wake up.
constexpr int64_t kLargePicture = 1920 * 1088;

bool SupportsGpu(const AVCodec& codec) noexcept
{
    for (int i = 0;; ++i)
    {
        const AVCodecHWConfig* config = avcodec_get_hw_config(&codec, i);
        if (!config)
        {
            return false;
        }
        if (config->pix_fmt == AV_PIX_FMT_D3D11 && (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
        {
            return true;
        }
    }
}

const AVCodec* FindDecoder(AVCodecID id, bool gpu) noexcept
{
    if (id == AV_CODEC_ID_AV1)
    {
        // The AV1 decoder of FFmpeg only drives GPUs; dav1d is the one for the CPU.
        return avcodec_find_decoder_by_name(gpu ? "av1" : "libdav1d");
    }
    return avcodec_find_decoder(id);
}

BufferPtr CreateDeviceContext(ID3D11Device* device)
{
    BufferPtr reference(av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA));
    THROW_IF_NULL_ALLOC(reference.get());
    auto* context = reinterpret_cast<AVHWDeviceContext*>(reference->data);
    auto* d3d = static_cast<AVD3D11VADeviceContext*>(context->hwctx);

    // The renderer uses the same device from other threads. FFmpeg takes this lock around every
    // sequence of calls that must not be interrupted.
    wil::com_ptr<ID3D11DeviceContext> immediate;
    device->GetImmediateContext(&immediate);
    auto lock = immediate.query<ID3D11Multithread>();
    lock->SetMultithreadProtected(TRUE);
    d3d->lock = [](void* context) { static_cast<ID3D11Multithread*>(context)->Enter(); };
    d3d->unlock = [](void* context) { static_cast<ID3D11Multithread*>(context)->Leave(); };
    d3d->lock_ctx = lock.get();
    context->user_opaque = lock.detach();
    context->free = [](AVHWDeviceContext* self) { static_cast<ID3D11Multithread*>(self->user_opaque)->Release(); };

    device->AddRef(); // released by FFmpeg
    d3d->device = device;
    ThrowIfAvFailed(av_hwdevice_ctx_init(reference.get()));
    return reference;
}

// The display card may lack the precise decode surface even if it lists the profile. For example,
// HEVC Main 12 needs P016, not just P010. A second card can have it as well as 4:2:2 support.
bool DeservesAnotherCard(const AVCodecContext& context) noexcept
{
    const AVPixFmtDescriptor* layout = av_pix_fmt_desc_get(context.sw_pix_fmt);
    const int64_t pixels = int64_t{context.coded_width} * context.coded_height;
    const bool is422 = layout && layout->log2_chroma_w == 1 && layout->log2_chroma_h == 0;
    const bool main12 = context.codec_id == AV_CODEC_ID_HEVC && context.sw_pix_fmt == AV_PIX_FMT_YUV420P12LE;
    return (is422 || main12) && pixels > kLargePicture;
}

LUID CardOf(ID3D11Device* device)
{
    wil::com_ptr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC description{};
    THROW_IF_FAILED(wil::com_query<IDXGIDevice>(device)->GetAdapter(&adapter));
    THROW_IF_FAILED(adapter->GetDesc(&description));
    return description.AdapterLuid;
}

} // namespace

int VideoDecoderOptions::ThreadCountFor(AVCodecID codec, int width, int height, int available) const noexcept
{
    if (threads > 0)
    {
        return threads; // an explicit request by the application
    }
    const int64_t pixels = int64_t{width} * height;
    int useful = pixels <= 1280 * 720 ? 4 : pixels <= 1920 * 1088 ? 8 : 16;
    if (codec == AV_CODEC_ID_CFHD)
    {
        // Each frame worker keeps its own large wavelet buffers. On 4K footage the extra copies can
        // cost more than the parallelism saves, especially while the first frames are still in flight.
        useful = 4;
    }
    else if (codec == AV_CODEC_ID_JPEG2000 && useful > 8)
    {
        // The workers are busy with arithmetic all the time. With one for every logical processor nothing is left
        // for the conversion of the pictures and for the player, and the film gets slower again. Each of them may
        // need 140 MB for a film of the cinema in 4K, and a 32-bit program only has room for a few.
        useful = sizeof(void*) == 4 ? 6 : 12;
    }
    else if (codec == AV_CODEC_ID_AV2 && useful == 8)
    {
        useful = 16; // for pictures with 10 bits, dav2d has hardly any assembly yet
    }
    return std::clamp(available, 1, useful);
}

VideoDecoder::VideoDecoder(StreamFormat format) : m_format(std::move(format)), m_reader(m_format)
{
    RedirectFFmpegLog();
    THROW_HR_IF(MF_E_INVALIDMEDIATYPE, m_format.codec->kind != MediaKind::Video);
    THROW_HR_IF_NULL(MF_E_INVALIDMEDIATYPE, FindDecoder(m_format.codec->avCodecId, false));
    if (m_format.codec->avCodecId == AV_CODEC_ID_HEVC)
    {
        m_highestLayer = HighestLayerIn(m_format.extradata);
    }
}

VideoDecoder::~VideoDecoder() = default;

void VideoDecoder::SetDevice(ID3D11Device* device)
{
    if (m_device.get() == device)
    {
        return;
    }
    Close();
    m_deviceContext.reset();
    m_device = device;
    m_nextCard = 0;
    m_onOtherCard = false;
    m_gpuFailed = false;
    if (device)
    {
        try
        {
            m_deviceContext = CreateDeviceContext(device);
        }
        catch (const wil::ResultException& error)
        {
            // Devices without video support exist: remote sessions, virtual machines, software rendering.
            Log(LogLevel::Info, "no GPU decoding on this device: 0x%08lX", error.GetErrorCode());
        }
    }
}

void VideoDecoder::SetOptions(const VideoDecoderOptions& options)
{
    if (m_options != options)
    {
        m_options = options;
        Close();
    }
}

void VideoDecoder::LeaveOut(double share) noexcept
{
    m_share = share;
    if (share > 0 && !std::exchange(m_isLateReported, true))
    {
        Log(LogLevel::Info, "the player is late, leaving out pictures that no other needs");
    }
}

const char* VideoDecoder::DecoderName() const noexcept
{
    return m_context ? m_context->codec->name : "";
}

void VideoDecoder::Close() noexcept
{
    m_context.reset();
    m_history.Clear();
    m_times.Reset();
    m_frames.clear();
    m_draining = false;
}

void VideoDecoder::Open()
{
    const AVCodec* gpuCodec = FindDecoder(m_format.codec->avCodecId, true);
    m_gpu = m_deviceContext && !m_gpuFailed && gpuCodec && SupportsGpu(*gpuCodec);
    m_gpuOffered = false;
    m_gpuRejected = false;
    m_driverRefused = false;
    m_consecutiveErrors = 0;

    const AVCodec* codec = m_gpu ? gpuCodec : FindDecoder(m_format.codec->avCodecId, false);
    CodecContextPtr context(avcodec_alloc_context3(codec));
    THROW_IF_NULL_ALLOC(context.get());
    ApplyStreamFormat(m_format, *context);
    context->opaque = this;
    // What is not meant to be seen on the left goes away completely, and not only as far as it is convenient.
    context->flags |= AV_CODEC_FLAG_UNALIGNED;
    // Every picture tells from which packet it is. PacketHistory wants to know.
    context->flags |= AV_CODEC_FLAG_COPY_OPAQUE;

    if (m_options.lowLatency)
    {
        context->flags |= AV_CODEC_FLAG_LOW_DELAY;
    }
    if (m_options.keyFramesOnly)
    {
        context->skip_frame = AVDISCARD_NONKEY;
    }
    if (m_gpu)
    {
        context->get_format = &VideoDecoder::ChooseFormat;
        context->hw_device_ctx = av_buffer_ref(m_deviceContext.get());
        THROW_IF_NULL_ALLOC(context->hw_device_ctx);
        context->extra_hw_frames = kExtraSurfaces;
        context->thread_count = 1;
    }
    else
    {
        const bool frameThreads = !m_options.lowLatency && !m_options.keyFramesOnly;
        context->thread_type = frameThreads ? FF_THREAD_FRAME | FF_THREAD_SLICE : FF_THREAD_SLICE;
        context->thread_count = m_options.ThreadCountFor(codec->id, m_format.width, m_format.height,
                                                         static_cast<int>(std::thread::hardware_concurrency()));
    }

    ThrowIfAvFailed(avcodec_open2(context.get(), codec, nullptr));
    m_context = std::move(context);
    Log(LogLevel::Info, "opened %s for %s, %dx%d, %s", codec->name, m_format.codec->id, m_format.width, m_format.height,
        m_gpu ? "GPU" : "CPU");
}

AVPixelFormat VideoDecoder::ChooseFormat(AVCodecContext* context, const AVPixelFormat* formats)
{
    // Only installed for GPU decoding. FFmpeg asks again without D3D11 when the driver refuses the
    // stream; in that case the decoder is replaced by one that is set up for something else.
    auto* self = static_cast<VideoDecoder*>(context->opaque);
    // FFmpeg also asks when the pictures get another size. VP9 does not need a key frame for that, but the new textures
    // do not have the pictures that the next one refers to.
    const bool missesPictures = context->codec_id == AV_CODEC_ID_VP9 && self->m_gpuOffered && !self->m_isKeyFrame;
    for (const AVPixelFormat* format = formats; *format != AV_PIX_FMT_NONE; ++format)
    {
        if (*format == AV_PIX_FMT_D3D11 && !missesPictures)
        {
            self->m_gpuOffered = true;
            return AV_PIX_FMT_D3D11;
        }
    }
    self->m_gpuRejected = true;
    return AV_PIX_FMT_NONE;
}

VideoDecoder::Description VideoDecoder::Describe()
{
    // The headers are read by the CPU decoder: FFmpeg's GPU-only AV1 decoder does not know the pixel
    // format before the first frame.
    Description description{
        .width = m_format.width,
        .height = m_format.height,
        .pixelAspect = m_format.pixelAspect,
        .frameRate = m_format.frameRate,
        .color = m_format.color,
    };
    const AVCodec* codec = FindDecoder(m_format.codec->avCodecId, false);
    CodecContextPtr context(avcodec_alloc_context3(codec));
    THROW_IF_NULL_ALLOC(context.get());
    ApplyStreamFormat(m_format, *context);
    context->thread_count = 1;
    if (avcodec_open2(context.get(), codec, nullptr) < 0)
    {
        return description;
    }
    const bool isNews = context->width != m_format.codedWidth || context->height != m_format.codedHeight;
    if (isNews && context->width > 0 && context->height > 0)
    {
        description.width = context->width;
        description.height = context->height;
    }
    description.pixelFormat = context->pix_fmt;
    if (context->sample_aspect_ratio.num > 0 && av_cmp_q(description.pixelAspect, {1, 1}) == 0)
    {
        description.pixelAspect = context->sample_aspect_ratio;
    }
    if (description.frameRate.num == 0 && context->framerate.num > 0)
    {
        description.frameRate = context->framerate;
    }
    const ColorDescription bitstream{context->color_primaries, context->color_trc, context->colorspace,
                                     context->color_range, context->chroma_sample_location};
    description.color = bitstream.CompletedBy(m_format.color);
    return description;
}

void VideoDecoder::Decode(IMFSample* sample)
{
    if (m_draining)
    {
        Flush();
    }
    m_reader.Read(sample, m_packets);
    const auto clear = wil::scope_exit([&] { m_packets.clear(); });
    for (const PacketPtr& packet : m_packets)
    {
        if (m_format.hasDecodingTimes)
        {
            packet->pts = AV_NOPTS_VALUE;
        }
        Submit(packet.get());
    }
}

void VideoDecoder::Decode(const AVPacket& packet)
{
    if (m_draining)
    {
        Flush();
    }
    Submit(&packet);
}

void VideoDecoder::Drain()
{
    if (m_draining)
    {
        return;
    }
    m_reader.Finish(m_packets);
    const auto clear = wil::scope_exit([&] { m_packets.clear(); });
    for (const PacketPtr& packet : m_packets)
    {
        Submit(packet.get());
    }
    if (m_context)
    {
        // From here on frames are fetched one at a time by Front(): the decoder may hold many of them.
        m_draining = true;
        avcodec_send_packet(m_context.get(), nullptr);
    }
}

void VideoDecoder::Flush()
{
    m_reader.Reset();
    m_history.Clear();
    m_times.Reset();
    m_frames.clear();
    m_draining = false;
    m_due = 0;
    m_isLateReported = false;
    if (RemembersAfterFlush(m_format.codec->avCodecId))
    {
        m_context.reset(); // the next packet opens it again
    }
    else if (m_context)
    {
        avcodec_flush_buffers(m_context.get());
    }
}

// Decodes a packet. If another decoder has had it before, this one leaves out the same pictures.
void VideoDecoder::Submit(const AVPacket* packet, std::optional<bool> decision)
{
    if (!m_context)
    {
        Open();
    }
    m_times.Add(*packet);
    m_isKeyFrame = (packet->flags & AV_PKT_FLAG_KEY) != 0;
    const bool mayBeLeftOut = decision ? *decision : MayBeLeftOut(*packet);
    const PacketPtr numbered = m_gpu ? m_history.Add(*packet, mayBeLeftOut) : nullptr;
    if (numbered)
    {
        packet = numbered.get();
    }
    if (!m_options.keyFramesOnly)
    {
        // The threads of FFmpeg get this setting together with the packet.
        m_context->skip_frame = mayBeLeftOut ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
    }

    int result = avcodec_send_packet(m_context.get(), packet);
    if (result == AVERROR(EAGAIN))
    {
        while (Receive())
        {
        }
        result = avcodec_send_packet(m_context.get(), packet);
    }
    if (result < 0)
    {
        NoteError(result);
    }
    while (!m_driverRefused && Receive())
    {
    }

    if (m_gpu && (m_gpuRejected || m_driverRefused || m_consecutiveErrors >= kMaxGpuErrors))
    {
        ContinueElsewhere(*packet, mayBeLeftOut);
    }
}

// Whether to do without the picture of a packet if no other refers to it. Only FFmpeg knows whether that is so, but it
// does not matter here: as long as the player is late, it is the turn of more and more packets.
bool VideoDecoder::MayBeLeftOut(const AVPacket& packet) noexcept
{
    // Pictures without a time follow the one before, so all of them count. In an AVI file with pictures that are shown
    // in another order, all of them are needed to know when.
    m_hasUntimed |= packet.pts == AV_NOPTS_VALUE;
    bool isNeeded = m_hasUntimed || (m_times.IsDecodingOrder() && m_context->has_b_frames > 0);
    if (m_format.codec->avCodecId == AV_CODEC_ID_HEVC)
    {
        // A picture of a lower temporal layer may be needed although it looks as if it was not. Only the headers tell
        // which layer is the highest one.
        const std::span<const uint8_t> data(packet.data, static_cast<size_t>(packet.size));
        const TemporalLayers layers = ReadTemporalLayers(data, LengthSizeOf(m_format.extradata));
        m_highestLayer = layers.highest >= 0 ? layers.highest : m_highestLayer;
        isNeeded |= m_highestLayer < 0 || layers.ofPicture != m_highestLayer;
    }
    if (isNeeded || m_share <= 0 || m_options.keyFramesOnly)
    {
        return false;
    }
    m_due += m_share;
    if (m_due < 1)
    {
        return false;
    }
    m_due -= 1;
    return true;
}

void VideoDecoder::NoteError(int error)
{
    ++m_consecutiveErrors;
    if (m_gpu && (error == kDriverError || error == kNoSurface))
    {
        m_driverRefused = true;
    }
    else if (error == AVERROR(ENOMEM))
    {
        ThrowIfAvFailed(error);
    }
}

// The device cannot decode the stream, or not all of it. Goes on with another graphics card or with the CPU, from the
// last key frame on.
void VideoDecoder::ContinueElsewhere(const AVPacket& last, bool mayBeLeftOut)
{
    std::deque<PacketHistory::Remembered> packets = m_history.Take();
    if (packets.empty())
    {
        packets.push_back({ClonePacket(last), mayBeLeftOut}); // the ones before are gone, but it is often a key frame
    }
    PacketHistory history = std::move(m_history);
    std::deque<FramePtr> frames = std::move(m_frames);
    const bool deservesAnotherCard = m_gpuOffered && !m_options.keyFramesOnly && DeservesAnotherCard(*m_context);
    Close();
    m_history = std::move(history);
    m_frames = std::move(frames);
    if (!deservesAnotherCard || !TakeAnotherCard())
    {
        Log(LogLevel::Info, "no GPU can decode this %s stream, continuing on the CPU", m_format.codec->id);
        m_gpuFailed = true;
    }
    Open();
    for (const auto& [packet, decision] : packets)
    {
        Submit(packet.get(), decision);
    }
}

// Prepares the next graphics card of the computer. Returns false if there is none that has not been tried.
bool VideoDecoder::TakeAnotherCard()
{
    try
    {
        const LUID own = CardOf(m_device.get());
        wil::com_ptr<IDXGIFactory1> factory;
        THROW_IF_FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        wil::com_ptr<IDXGIAdapter1> adapter;
        while (factory->EnumAdapters1(m_nextCard, adapter.put()) == S_OK)
        {
            ++m_nextCard;
            DXGI_ADAPTER_DESC1 description{};
            THROW_IF_FAILED(adapter->GetDesc1(&description));
            const bool isOwn = memcmp(&description.AdapterLuid, &own, sizeof(own)) == 0;
            wil::com_ptr<ID3D11Device> device;
            if (isOwn || (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 ||
                FAILED(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                         D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, device.put(),
                                         nullptr, nullptr)))
            {
                continue;
            }
            m_deviceContext = CreateDeviceContext(device.get());
            m_onOtherCard = true;
            Log(LogLevel::Info, "trying to decode this %s stream on %ls", m_format.codec->id, description.Description);
            return true;
        }
    }
    CATCH_LOG();
    return false;
}

// Reduces a picture to what is meant to be seen. FrameWriter finds the beginning of one on the GPU itself.
void VideoDecoder::Crop(AVFrame& frame) const
{
    if (frame.hw_frames_ctx)
    {
        // FFmpeg has only taken away what the stream does not want on the right and at the bottom.
        frame.width -= static_cast<int>(frame.crop_left);
        frame.height -= static_cast<int>(frame.crop_top);
    }

    // The container may want even less. If it is right about the size, the stream does not say anything about that.
    const bool isWhole = frame.width == m_format.codedWidth && frame.height == m_format.codedHeight;
    if (!isWhole || (m_format.width == frame.width && m_format.height == frame.height))
    {
        return;
    }
    // Multiples of four leave the colours and the fields of interlaced pictures where they belong.
    const int left = m_format.left & ~3;
    const int top = m_format.top & ~3;
    frame.crop_left += static_cast<size_t>(left);
    frame.crop_top += static_cast<size_t>(top);
    if (frame.hw_frames_ctx)
    {
        frame.width = m_format.width;
        frame.height = m_format.height;
        return;
    }
    frame.crop_right = static_cast<size_t>(frame.width - left - m_format.width);
    frame.crop_bottom = static_cast<size_t>(frame.height - top - m_format.height);
    ThrowIfAvFailed(av_frame_apply_cropping(&frame, AV_FRAME_CROP_UNALIGNED));
}

// Sends a picture of another graphics card on its way to system memory.
bool VideoDecoder::BringOver(FramePtr& frame) noexcept
{
    try
    {
        frame = m_textures.Begin(*frame);
        return true;
    }
    CATCH_LOG();
    return false;
}

// Moves one frame from the decoder to the queue. Returns false when there is none.
bool VideoDecoder::Receive()
{
    // An error concerns one damaged frame; the ones after it may be fine.
    for (int errors = 0; errors < 64;)
    {
        FramePtr frame = AllocateFrame();
        const int result = avcodec_receive_frame(m_context.get(), frame.get());
        if (result == 0)
        {
            frame->best_effort_timestamp = m_times.TimeOf(*frame, m_context->has_b_frames);
            m_consecutiveErrors = 0;
            if (m_history.IsRepeated(*frame))
            {
                m_history.Deliver(*frame);
                continue;
            }
            Crop(*frame);
            if (m_gpu && m_onOtherCard && !BringOver(frame))
            {
                NoteError(kDriverError);
                return false;
            }
            m_history.Deliver(*frame);
            m_frames.push_back(std::move(frame));
            return true;
        }
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
        {
            return false;
        }
        ++errors;
        NoteError(result);
        if (m_gpuRejected || m_driverRefused)
        {
            return false;
        }
    }
    return false;
}

const AVFrame* VideoDecoder::Front()
{
    if (m_frames.empty() && m_draining && !Receive())
    {
        // Everything is out. The decoder accepts input again after a flush.
        Flush();
    }
    if (m_frames.empty())
    {
        return nullptr;
    }
    AVFrame& frame = *m_frames.front();
    if (TextureReader::IsOnItsWay(frame))
    {
        // It may take its time while the next picture is decoded, if there is one.
        if (m_frames.size() == 1 && !m_draining && !m_options.lowLatency)
        {
            return nullptr;
        }
        TextureReader::Finish(frame);
        if (frame.format == AV_PIX_FMT_P012LE)
        {
            m_frames.front() = PlanarMain12(frame);
        }
    }
    return m_frames.front().get();
}

void VideoDecoder::Pop()
{
    if (!m_frames.empty())
    {
        m_frames.pop_front();
    }
}

bool VideoDecoder::HasOutput()
{
    return Front() != nullptr;
}

} // namespace lc
