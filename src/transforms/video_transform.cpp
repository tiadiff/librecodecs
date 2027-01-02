#include "pch.h"

#include "transforms/video_transform.h"
#include "common/log.h"

namespace lc
{
namespace
{

// The settings a caller can change, with their defaults.
struct Setting
{
    const GUID& key;
    UINT32 defaultValue;
};

const Setting kSettings[] = {
    {CODECAPI_AVLowLatencyMode, FALSE},
    {CODECAPI_AVDecVideoThumbnailGenerationMode, FALSE},
    {CODECAPI_AVDecNumWorkerThreads, UINT32_MAX}, // chosen by the decoder
};

const Setting* FindSetting(const GUID* api) noexcept
{
    const auto found =
        std::ranges::find_if(kSettings, [&](const Setting& setting) { return api && setting.key == *api; });
    return found == std::end(kSettings) ? nullptr : found;
}

// How a player that decides itself tells how many of the pictures that no other refers to it can do without: a third,
// two thirds, or all of them.
constexpr MF_QUALITY_DROP_MODE kMaxDropMode = MF_DROP_MODE_3;

constexpr int EvenUp(int value) noexcept
{
    return (value + 1) & ~1;
}

bool IsRgb(AVPixelFormat format) noexcept
{
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(format);
    return descriptor && (descriptor->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) != 0;
}

bool IsHdr(const ColorDescription& color) noexcept
{
    return color.transfer == AVCOL_TRC_SMPTE2084 || color.transfer == AVCOL_TRC_ARIB_STD_B67;
}

// The layout of the picture data; for a picture on the GPU, that of the texture.
AVPixelFormat LayoutOf(const AVFrame& frame) noexcept
{
    if (frame.hw_frames_ctx)
    {
        return reinterpret_cast<const AVHWFramesContext*>(frame.hw_frames_ctx->data)->sw_format;
    }
    return static_cast<AVPixelFormat>(frame.format);
}

// What the pictures probably look like when neither the source nor their headers tell.
AVPixelFormat GuessPixelFormat(const StreamFormat& stream, const ColorDescription& color) noexcept
{
    if (stream.codec->avCodecId == AV_CODEC_ID_PNG)
    {
        return stream.bitsPerCodedSample == 32 ? AV_PIX_FMT_RGBA : AV_PIX_FMT_RGB24;
    }
    const bool isMain10 =
        stream.codec->avCodecId == AV_CODEC_ID_HEVC && stream.profile == eAVEncH265VProfile_Main_420_10;
    return isMain10 || IsHdr(color) ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P;
}

bool DifferOnlyInPalette(IMFMediaType* first, IMFMediaType* second)
{
    const auto withoutPalette = [](IMFMediaType* type) {
        wil::com_ptr<IMFAttributes> attributes;
        THROW_IF_FAILED(MFCreateAttributes(&attributes, 16));
        THROW_IF_FAILED(type->CopyAllItems(attributes.get()));
        THROW_IF_FAILED(attributes->DeleteItem(MF_MT_PALETTE));
        THROW_IF_FAILED(attributes->DeleteItem(MF_MT_USER_DATA));
        return attributes;
    };
    BOOL same = FALSE;
    THROW_IF_FAILED(withoutPalette(first)->Compare(withoutPalette(second).get(), MF_ATTRIBUTES_MATCH_ALL_ITEMS, &same));
    return same != FALSE;
}

bool SameSubtypes(const std::vector<OutputFormat>& first, const std::vector<OutputFormat>& second) noexcept
{
    return std::ranges::equal(first, second, {}, &OutputFormat::subtype, &OutputFormat::subtype);
}

int DepthOf(AVPixelFormat format) noexcept
{
    return av_pix_fmt_desc_get(format)->comp[0].depth;
}

DWORD WindowsBuild() noexcept
{
    static const DWORD build = [] {
        using RtlGetVersion = LONG(WINAPI*)(OSVERSIONINFOW*);
        const auto getVersion =
            reinterpret_cast<RtlGetVersion>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
        OSVERSIONINFOW version{.dwOSVersionInfoSize = sizeof(version)};
        return getVersion && getVersion(&version) == 0 ? version.dwBuildNumber : 0;
    }();
    return build;
}

// The MediaPlayer of older versions fails with films that have more than 8 bits and the colours of television before
// HD, as long as nobody has given it a place for the pictures. Seen with build 20348, but not with 26100.
bool PlayerKnowsAllColors() noexcept
{
    return WindowsBuild() >= 26100;
}

// The video processor of Windows 10 fails with 10 bits in the colours of BT.709 or sRGB when it runs in software. The
// extension of Microsoft for HEIF needs it for every photo it gets in P010. Seen with build 19045.
bool ExtensionKnowsDeepColor(const ColorDescription& color) noexcept
{
    return WindowsBuild() >= 22000 || IsHdr(color) || color.primaries == AVCOL_PRI_BT2020;
}

// Whether the extension uses the matrix of BT.709 for a photo in NV12 although the file names another one. It does so
// with a picture in one piece, but not with the tiles that phones divide their photos into. Nothing but the size tells
// them apart: 512 pixels in both directions are usual.
bool ExtensionMistakesMatrix(const ColorDescription& color, int width, int height) noexcept
{
    const bool isTile = width == height && width <= 512 && std::has_single_bit(static_cast<unsigned>(width));
    return !isTile && (color.primaries == AVCOL_PRI_BT709 || color.primaries == AVCOL_PRI_UNSPECIFIED) &&
           color.matrix != AVCOL_SPC_BT709 && color.matrix != AVCOL_SPC_UNSPECIFIED;
}

} // namespace

VideoTransform::VideoTransform()
{
    IMFAttributes* attributes = Attributes();
    THROW_IF_FAILED(attributes->SetUINT32(MF_SA_D3D11_AWARE, TRUE));
    THROW_IF_FAILED(attributes->SetUINT32(MF_SA_D3D_AWARE, TRUE));
    THROW_IF_FAILED(attributes->SetUINT32(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE, TRUE));
    for (const Setting& setting : kSettings)
    {
        THROW_IF_FAILED(attributes->SetUINT32(setting.key, setting.defaultValue));
    }
}

std::vector<GUID> VideoTransform::InputSubtypes() const
{
    std::vector<GUID> guids;
    for (const Codec& codec : Codecs())
    {
        if (codec.kind == MediaKind::Video)
        {
            for (const Subtype& subtype : SubtypesOf(codec))
            {
                guids.push_back(subtype.guid);
            }
        }
    }
    return guids;
}

DWORD VideoTransform::InputStreamFlags() const noexcept
{
    return m_decoder && m_stream.framing == Framing::Stream
               ? 0
               : MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
}

DWORD VideoTransform::MaxOutputSize()
{
    if (!m_decoder)
    {
        return 0;
    }
    const auto formats = AvailableFormats();
    const GUID& subtype = m_selected ? m_selected->subtype : formats.front().subtype;
    UINT32 size = 0;
    THROW_IF_FAILED(MFCalculateImageSize(subtype, EvenUp(m_announced.width), EvenUp(m_announced.height), &size));
    return size;
}

void VideoTransform::BeginStream(IMFMediaType* type)
{
    m_stream = ReadStreamFormat(type);
    m_decoder = std::make_unique<VideoDecoder>(m_stream);
    m_decoder->SetDevice(m_device.get());
    m_dolbyVision.Reset();
    m_nextTime = 0;
    m_discontinuity = false;
    m_lateness.Reset();

    const VideoDecoder::Description description = m_decoder->Describe();
    m_announced = {
        .width = description.width,
        .height = description.height,
        .pixelFormat = description.pixelFormat,
        .pixelAspect = description.pixelAspect.num > 0 ? description.pixelAspect : AVRational{1, 1},
        .frameRate = description.frameRate,
        .color = description.color,
        .hdr = m_stream.hdr,
    };
    if (m_stream.hasDolbyVisionColors)
    {
        m_announced.color = kHdr10.CompletedBy(description.color); // see Describe()
    }
    if (m_announced.width <= 0 || m_announced.height <= 0)
    {
        // Nothing is known yet. The first picture will announce the real size.
        m_announced.width = 1920;
        m_announced.height = 1080;
    }
    if (m_announced.pixelFormat == AV_PIX_FMT_NONE)
    {
        m_announced.pixelFormat = m_stream.pixelFormat;
    }
    if (m_announced.pixelFormat == AV_PIX_FMT_NONE)
    {
        m_announced.pixelFormat = GuessPixelFormat(m_stream, m_announced.color);
        // The source of a film in HEVC always knows something. Web browsers do not, and feed the decoder themselves.
        m_announced.hasUnknownDepth = m_stream.codec->avCodecId == AV_CODEC_ID_HEVC && m_stream.profile == 0;
    }
}

bool VideoTransform::ContinueStream(IMFMediaType* before, IMFMediaType* now)
{
    // The AVI source delivers a new type when the colours change, between two pictures that belong together.
    StreamFormat stream = ReadStreamFormat(now);
    if (m_stream.palette.empty() || stream.palette.empty() || !DifferOnlyInPalette(before, now))
    {
        return false;
    }
    m_stream = std::move(stream);
    m_decoder->SetPalette(m_stream.palette);
    return true;
}

void VideoTransform::EndStream()
{
    m_decoder.reset();
    m_selected.reset();
}

std::vector<OutputFormat> VideoTransform::FormatsFor(const PictureFormat& pictures) const
{
    std::vector<OutputFormat> formats = OutputFormatsFor(pictures.pixelFormat, m_textureFormats);
    const AVPixFmtDescriptor* layout = av_pix_fmt_desc_get(pictures.pixelFormat);
    const bool isOlder = pictures.color.WithUsualMatrix(pictures.width, pictures.height).IsOlderTelevision();
    if (!m_stream.IsStillImage() && !IsRgb(pictures.pixelFormat) && isOlder && !PlayerKnowsAllColors())
    {
        std::ranges::stable_partition(formats,
                                      [](const OutputFormat& format) { return DepthOf(format.pixelFormat) == 8; });
    }
    if (m_stream.IsStillImage() && layout)
    {
        // The extension of Microsoft for HEIF takes the first one. But in P010 it refuses photos without colour. And in
        // NV12 it uses the matrix of BT.709 when the primaries are those of BT.709 or sRGB, whatever the file says.
        // Where it fails with P010, there is only NV12, and ConfigureWriter() makes up for the matrix.
        const ColorDescription& color = m_stream.color;
        if (!ExtensionKnowsDeepColor(color))
        {
            std::erase_if(formats, [](const OutputFormat& format) { return DepthOf(format.pixelFormat) > 8; });
        }
        const bool isMixed = ExtensionKnowsDeepColor(color) && color.primaries == AVCOL_PRI_BT709 &&
                             color.transfer != AVCOL_TRC_UNSPECIFIED && color.matrix != AVCOL_SPC_BT709 &&
                             color.matrix != AVCOL_SPC_UNSPECIFIED;
        const GUID best = layout->nb_components == 1 ? MFVideoFormat_NV12
                          : isMixed                  ? MFVideoFormat_P010
                                                     : formats.front().subtype;
        std::ranges::stable_partition(formats, [&](const OutputFormat& format) { return format.subtype == best; });
    }
    return formats;
}

std::vector<OutputFormat> VideoTransform::AvailableFormats() const
{
    std::vector<OutputFormat> formats = FormatsFor(m_announced);
    if (m_announced.hasUnknownDepth)
    {
        // Firefox takes P010 for films with 10 bits after the first picture. But if it is offered before, Firefox asks
        // the graphics card for something that does not exist, and gives up.
        const int depth = DepthOf(m_announced.pixelFormat);
        std::erase_if(formats, [&](const OutputFormat& format) { return DepthOf(format.pixelFormat) > depth; });
    }
    return formats;
}

wil::com_ptr<IMFMediaType> VideoTransform::CreateOutputType(const OutputFormat& format) const
{
    const UINT32 width = EvenUp(m_announced.width);
    const UINT32 height = EvenUp(m_announced.height);

    wil::com_ptr<IMFMediaType> type;
    THROW_IF_FAILED(MFCreateMediaType(&type));
    THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, format.subtype));
    THROW_IF_FAILED(MFSetAttributeSize(type.get(), MF_MT_FRAME_SIZE, width, height));
    if (m_announced.frameRate.num > 0)
    {
        THROW_IF_FAILED(
            MFSetAttributeRatio(type.get(), MF_MT_FRAME_RATE, m_announced.frameRate.num, m_announced.frameRate.den));
    }
    THROW_IF_FAILED(MFSetAttributeRatio(type.get(), MF_MT_PIXEL_ASPECT_RATIO, m_announced.pixelAspect.num,
                                        m_announced.pixelAspect.den));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, m_stream.codec->canBeInterlaced
                                                              ? MFVideoInterlace_MixedInterlaceOrProgressive
                                                              : MFVideoInterlace_Progressive));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE));

    UINT32 size = 0;
    THROW_IF_FAILED(MFCalculateImageSize(format.subtype, width, height, &size));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_SAMPLE_SIZE, size));
    // Rows run from top to bottom, also for RGB, where Windows would assume the opposite.
    LONG stride = 0;
    THROW_IF_FAILED(MFGetStrideForBitmapInfoHeader(format.subtype.Data1, width, &stride));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(std::abs(stride))));

    const MFVideoArea area{{0, 0}, {0, 0}, {m_announced.width, m_announced.height}};
    const auto* areaBytes = reinterpret_cast<const UINT8*>(&area);
    if (static_cast<int>(width) != m_announced.width || static_cast<int>(height) != m_announced.height)
    {
        THROW_IF_FAILED(type->SetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, areaBytes, sizeof(area)));
    }
    if (m_announced.isSeen)
    {
        THROW_IF_FAILED(type->SetBlob(MF_MT_GEOMETRIC_APERTURE, areaBytes, sizeof(area)));
    }
    if (m_stream.rotation != 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_VIDEO_ROTATION, m_stream.rotation));
    }

    ColorDescription color = m_announced.color;
    if (IsRgb(m_announced.pixelFormat))
    {
        // FrameWriter converts RGB with these parameters.
        const bool toYuv = !IsRgb(format.pixelFormat);
        color.matrix = toYuv ? AVCOL_SPC_BT709 : AVCOL_SPC_UNSPECIFIED;
        color.range = toYuv ? AVCOL_RANGE_MPEG : AVCOL_RANGE_JPEG;
    }
    else if (!m_stream.IsStillImage())
    {
        color = color.WithUsualMatrix(m_announced.width, m_announced.height);
    }
    WriteColor(type.get(), color);
    WriteHdr(type.get(), m_announced.hdr);
    return type;
}

std::vector<wil::com_ptr<IMFMediaType>> VideoTransform::OutputTypes()
{
    std::vector<wil::com_ptr<IMFMediaType>> types;
    for (const OutputFormat& format : AvailableFormats())
    {
        types.push_back(CreateOutputType(format));
    }
    return types;
}

void VideoTransform::SelectOutputType(size_t index, IMFMediaType* type)
{
    m_selected = AvailableFormats().at(index);
    // When the input changes in the middle of a stream, the type can stay the one from before.
    m_announced.isSeen = m_announced.isSeen || SUCCEEDED(type->GetItem(MF_MT_GEOMETRIC_APERTURE, nullptr));
    ConfigureWriter();
}

void VideoTransform::ConfigureWriter()
{
    m_writer.SetFormat(*m_selected, m_announced.width, m_announced.height, OutputStreamAttributes());
    const ColorDescription& color = m_stream.color;
    const bool isMistaken = m_stream.IsStillImage() && !ExtensionKnowsDeepColor(color) &&
                            ExtensionMistakesMatrix(color, m_announced.width, m_announced.height);
    m_writer.ConvertMatrixFrom(isMistaken ? color.matrix : AVCOL_SPC_UNSPECIFIED);
}

void VideoTransform::Decode(IMFSample* sample)
{
    FollowDeviceChange();

    IMFAttributes* attributes = Attributes();
    const UINT32 threads = MFGetAttributeUINT32(attributes, CODECAPI_AVDecNumWorkerThreads, UINT32_MAX);
    m_decoder->SetOptions({
        .lowLatency = MFGetAttributeUINT32(attributes, CODECAPI_AVLowLatencyMode, FALSE) != 0 ||
                      MFGetAttributeUINT32(attributes, MF_LOW_LATENCY, FALSE) != 0,
        .keyFramesOnly = MFGetAttributeUINT32(attributes, CODECAPI_AVDecVideoThumbnailGenerationMode, FALSE) != 0,
        .threads = threads <= 64 ? static_cast<int>(threads) : 0,
    });

    if (MFGetAttributeUINT32(sample, MFSampleExtension_Discontinuity, FALSE))
    {
        m_discontinuity = true;
    }
    // In the colours of Dolby Vision, every picture brings instructions, and one without them follows those before it.
    // It has not been tried whether the colours stay right when some of them are missing.
    const bool needsAll = m_stream.hasDolbyVisionColors || m_dolbyVision.Instructions();
    const double wanted = static_cast<double>(m_dropMode) / static_cast<double>(kMaxDropMode);
    m_decoder->LeaveOut(needsAll ? 0 : std::max(m_lateness.Share(), wanted));
    m_decoder->Decode(sample);
}

void VideoTransform::Drain()
{
    m_decoder->Drain();
}

void VideoTransform::Flush()
{
    m_decoder->Flush();
    m_nextTime = 0;
    m_discontinuity = false;
    m_lateness.Reset();
}

bool VideoTransform::HasOutput()
{
    return m_decoder->HasOutput();
}

VideoTransform::PictureFormat VideoTransform::Describe(const AVFrame& frame) const
{
    PictureFormat format = m_announced;
    format.width = frame.width;
    format.height = frame.height;
    format.pixelFormat = LayoutOf(frame);
    format.isSeen = true;
    format.hasUnknownDepth = false;

    // Square pixels are what containers claim when they do not know better.
    const bool containerKnowsAspect = m_stream.pixelAspect.num > 0 && av_cmp_q(m_stream.pixelAspect, {1, 1}) != 0;
    if (!containerKnowsAspect && frame.sample_aspect_ratio.num > 0 && frame.sample_aspect_ratio.den > 0)
    {
        format.pixelAspect = frame.sample_aspect_ratio;
    }
    const ColorDescription bitstream{frame.color_primaries, frame.color_trc, frame.colorspace, frame.color_range,
                                     frame.chroma_location};
    format.color = bitstream.CompletedBy(m_stream.color);
    if (HdrMetadata hdr = ReadHdr(frame); !hdr.IsEmpty())
    {
        format.hdr = hdr;
    }
    if (const DolbyVision* instructions = m_dolbyVision.Instructions())
    {
        // This is what NextSample() makes of the picture.
        format.color = kHdr10.CompletedBy(format.color);
        format.hdr = instructions->hdr;
    }
    return format;
}

bool VideoTransform::NeedsNewType(const PictureFormat& actual) const
{
    // The decoders of Windows always announce the first picture, and MediaPlayer relies on it: while nobody has given
    // it a place to show the film, for example because only the sound is of interest, it prepares its output then, and
    // waits forever otherwise.
    if (!m_announced.isSeen)
    {
        return true;
    }
    if (actual.width != m_announced.width || actual.height != m_announced.height ||
        av_cmp_q(actual.pixelAspect, m_announced.pixelAspect) != 0)
    {
        return true;
    }
    if (!SameSubtypes(FormatsFor(actual), AvailableFormats()))
    {
        return true;
    }
    // The siting is left out: it is a detail that is not worth interrupting playback for.
    const ColorDescription& before = m_announced.color;
    const ColorDescription& now = actual.color;
    if (now.primaries != before.primaries || now.transfer != before.transfer || now.matrix != before.matrix ||
        now.range != before.range)
    {
        return true;
    }
    return IsHdr(now) && m_announced.hdr.IsEmpty() && !actual.hdr.IsEmpty();
}

bool VideoTransform::FormatChanged()
{
    const AVFrame* frame = m_decoder->Front();
    if (!frame)
    {
        return false;
    }
    m_dolbyVision.Read(*frame);
    const PictureFormat actual = Describe(*frame);
    if (!NeedsNewType(actual))
    {
        return false;
    }
    Log(LogLevel::Info, "pictures are %dx%d %s", actual.width, actual.height, av_get_pix_fmt_name(actual.pixelFormat));
    m_announced = actual;
    m_selected.reset();
    return true;
}

wil::com_ptr<IMFSample> VideoTransform::NextSample()
{
    const AVFrame* frame = m_decoder->Front();
    if (!frame)
    {
        return nullptr;
    }
    m_dolbyVision.Read(*frame);
    wil::com_ptr<IMFSample> sample =
        m_writer.Write(m_dolbyVision.Instructions() ? m_dolbyVision.Convert(*frame) : *frame);

    int64_t duration = frame->duration;
    if (duration <= 0 && m_announced.frameRate.num > 0)
    {
        duration = av_rescale(kTicksPerSecond, m_announced.frameRate.den, m_announced.frameRate.num);
    }
    const int64_t time = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : m_nextTime;
    m_nextTime = time + std::max<int64_t>(duration, 0);
    THROW_IF_FAILED(sample->SetSampleTime(time));
    if (duration > 0)
    {
        THROW_IF_FAILED(sample->SetSampleDuration(duration));
    }

    THROW_IF_FAILED(sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE));
    if (m_stream.codec->canBeInterlaced)
    {
        const bool interlaced = (frame->flags & AV_FRAME_FLAG_INTERLACED) != 0;
        const bool topFirst = (frame->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST) != 0;
        THROW_IF_FAILED(sample->SetUINT32(MFSampleExtension_Interlaced, interlaced));
        THROW_IF_FAILED(sample->SetUINT32(MFSampleExtension_BottomFieldFirst, interlaced && !topFirst));
        THROW_IF_FAILED(sample->SetUINT32(MFSampleExtension_RepeatFirstField, frame->repeat_pict == 1));
    }
    if (std::exchange(m_discontinuity, false))
    {
        THROW_IF_FAILED(sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE));
    }
    m_decoder->Pop();
    return sample;
}

// --- Players that are late ------------------------------------------------------------------------------------
// The player calls these while others decode, so none of them waits for the lock.

IFACEMETHODIMP VideoTransform::NotifyQualityEvent(IMFMediaEvent* event, DWORD* flags)
{
    RETURN_HR_IF(E_POINTER, !event || !flags);
    *flags = 0;
    GUID kind{};
    wil::unique_prop_variant lag;
    if (SUCCEEDED(event->GetExtendedType(&kind)) && kind == MF_QUALITY_NOTIFY_SAMPLE_LAG &&
        SUCCEEDED(event->GetValue(&lag)) && lag.vt == VT_I8 && !m_lateness.Note(lag.hVal.QuadPart, MFGetSystemTime()))
    {
        *flags = MF_QUALITY_CANNOT_KEEP_UP; // so Windows asks the source or the renderer to leave out more
    }
    return S_OK;
}

IFACEMETHODIMP VideoTransform::SetDropMode(MF_QUALITY_DROP_MODE mode)
{
    if (static_cast<unsigned>(mode) > static_cast<unsigned>(kMaxDropMode))
    {
        return MF_E_NO_MORE_DROP_MODES;
    }
    m_dropMode = mode;
    return S_OK;
}

IFACEMETHODIMP VideoTransform::SetQualityLevel(MF_QUALITY_LEVEL level)
{
    return level == MF_QUALITY_NORMAL ? S_OK : MF_E_NO_MORE_QUALITY_LEVELS;
}

IFACEMETHODIMP VideoTransform::GetDropMode(MF_QUALITY_DROP_MODE* mode)
{
    RETURN_HR_IF_NULL(E_POINTER, mode);
    *mode = m_dropMode;
    return S_OK;
}

IFACEMETHODIMP VideoTransform::GetQualityLevel(MF_QUALITY_LEVEL* level)
{
    RETURN_HR_IF_NULL(E_POINTER, level);
    *level = MF_QUALITY_NORMAL;
    return S_OK;
}

IFACEMETHODIMP VideoTransform::DropTime(LONGLONG)
{
    return MF_E_DROPTIME_NOT_SUPPORTED;
}

IFACEMETHODIMP VideoTransform::GetMaximumDropMode(MF_QUALITY_DROP_MODE* mode)
{
    RETURN_HR_IF_NULL(E_POINTER, mode);
    *mode = kMaxDropMode;
    return S_OK;
}

IFACEMETHODIMP VideoTransform::GetMinimumQualityLevel(MF_QUALITY_LEVEL* level)
{
    RETURN_HR_IF_NULL(E_POINTER, level);
    *level = MF_QUALITY_NORMAL;
    return S_OK;
}

// --- Direct3D ------------------------------------------------------------------------------------------------

void VideoTransform::SetDeviceManager(IUnknown* unknown)
{
    wil::com_ptr<IMFDXGIDeviceManager> manager;
    if (unknown)
    {
        manager = wil::try_com_query<IMFDXGIDeviceManager>(unknown);
        // A Direct3D 9 manager, for example. The caller goes on without one.
        THROW_HR_IF_NULL(MF_E_UNSUPPORTED_D3D_TYPE, manager);
    }
    CloseDevice();
    m_manager = std::move(manager);
    OpenDevice();
    if (m_manager && !m_device)
    {
        CloseDevice();
        m_manager.reset();
        THROW_HR(MF_E_UNSUPPORTED_D3D_TYPE);
    }
}

void VideoTransform::OpenDevice()
{
    if (m_manager)
    {
        THROW_IF_FAILED(m_manager->OpenDeviceHandle(&m_deviceHandle));
        THROW_IF_FAILED(m_manager->GetVideoService(m_deviceHandle, IID_PPV_ARGS(&m_device)));
        m_textureFormats = TextureFormatsOf(m_device.get());
        if (std::ranges::find(m_textureFormats, DXGI_FORMAT_NV12) == m_textureFormats.end())
        {
            // Not made for video. The pictures go through system memory then.
            m_textureFormats.clear();
            m_device.reset();
        }
    }
    m_writer.SetDevice(m_device ? m_manager.get() : nullptr, m_device.get());
    m_dolbyVision.SetDevice(m_device.get());
    if (m_decoder)
    {
        m_decoder->SetDevice(m_device.get());
    }
    if (m_selected)
    {
        ConfigureWriter();
    }
}

void VideoTransform::CloseDevice() noexcept
{
    if (m_manager && m_deviceHandle)
    {
        m_manager->CloseDeviceHandle(m_deviceHandle);
    }
    m_deviceHandle = nullptr;
    m_device.reset();
    m_textureFormats.clear();
}

void VideoTransform::FollowDeviceChange()
{
    // The device is replaced when the driver restarts or the window moves to another adapter.
    if (m_manager && m_manager->TestDevice(m_deviceHandle) == MF_E_DXGI_NEW_VIDEO_DEVICE)
    {
        Log(LogLevel::Info, "the Direct3D device has changed");
        CloseDevice();
        OpenDevice();
    }
}

// --- ICodecAPI -------------------------------------------------------------------------------------------------

IFACEMETHODIMP VideoTransform::IsSupported(const GUID* api)
{
    return FindSetting(api) ? S_OK : E_NOTIMPL;
}

IFACEMETHODIMP VideoTransform::IsModifiable(const GUID* api)
{
    return FindSetting(api) ? S_OK : S_FALSE;
}

IFACEMETHODIMP VideoTransform::GetParameterRange(const GUID*, VARIANT*, VARIANT*, VARIANT*)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP VideoTransform::GetParameterValues(const GUID*, VARIANT**, ULONG*)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP VideoTransform::GetDefaultValue(const GUID* api, VARIANT* variant)
{
    RETURN_HR_IF_NULL(E_POINTER, variant);
    const Setting* setting = FindSetting(api);
    if (!setting)
    {
        return E_NOTIMPL;
    }
    variant->vt = VT_UI4;
    variant->ulVal = setting->defaultValue;
    return S_OK;
}

IFACEMETHODIMP VideoTransform::GetValue(const GUID* api, VARIANT* variant)
try
{
    RETURN_HR_IF_NULL(E_POINTER, variant);
    const Setting* setting = FindSetting(api);
    if (!setting)
    {
        return E_NOTIMPL;
    }
    const auto lock = m_lock.lock();
    variant->vt = VT_UI4;
    variant->ulVal = MFGetAttributeUINT32(Attributes(), setting->key, setting->defaultValue);
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP VideoTransform::SetValue(const GUID* api, VARIANT* variant)
try
{
    RETURN_HR_IF_NULL(E_POINTER, variant);
    const Setting* setting = FindSetting(api);
    if (!setting)
    {
        return E_NOTIMPL;
    }
    UINT32 number = 0;
    switch (variant->vt)
    {
    case VT_BOOL:
        number = variant->boolVal != VARIANT_FALSE;
        break;
    case VT_UI4:
    case VT_UINT:
        number = variant->ulVal;
        break;
    case VT_I4:
    case VT_INT:
        number = static_cast<UINT32>(variant->lVal);
        break;
    default:
        return E_INVALIDARG;
    }
    const auto lock = m_lock.lock();
    return Attributes()->SetUINT32(setting->key, number);
}
CATCH_RETURN();

IFACEMETHODIMP VideoTransform::RegisterForEvent(const GUID*, LONG_PTR)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP VideoTransform::UnregisterForEvent(const GUID*)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP VideoTransform::SetAllDefaults()
try
{
    const auto lock = m_lock.lock();
    for (const Setting& setting : kSettings)
    {
        RETURN_IF_FAILED(Attributes()->SetUINT32(setting.key, setting.defaultValue));
    }
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP VideoTransform::SetValueWithNotify(const GUID*, VARIANT*, GUID**, ULONG*)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP VideoTransform::SetAllDefaultsWithNotify(GUID**, ULONG*)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP VideoTransform::GetAllSettings(IStream*)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP VideoTransform::SetAllSettings(IStream*)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP VideoTransform::SetAllSettingsWithNotify(IStream*, GUID**, ULONG*)
{
    return E_NOTIMPL;
}

} // namespace lc
