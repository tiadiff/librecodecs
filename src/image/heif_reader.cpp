#include "pch.h"

#include "image/heif_reader.h"
#include "common/log.h"

#include <atomic>
#include <cmath>
#include <thread>

#include <wincodec.h>

namespace lc
{
namespace
{

// Phones store photos as dozens of small pictures; more threads than this do not make them faster.
constexpr size_t kMaxThreads = 8;

// How often an image is made of others that are made of others.
constexpr int kDeepest = 4;

// How many images one is made of, apart from the tiles of a grid.
constexpr int kMostImages = 256;

struct CodedType
{
    uint32_t type;
    AVCodecID codec;
    uint32_t configuration; // the property with what the decoder has to know
};

constexpr CodedType kCodedTypes[] = {
    {HeifName("hvc1"), AV_CODEC_ID_HEVC, HeifName("hvcC")},     {HeifName("hev1"), AV_CODEC_ID_HEVC, HeifName("hvcC")},
    {HeifName("av01"), AV_CODEC_ID_AV1, HeifName("av1C")},      {HeifName("avc1"), AV_CODEC_ID_H264, HeifName("avcC")},
    {HeifName("vvc1"), AV_CODEC_ID_VVC, HeifName("vvcC")},      {HeifName("jpeg"), AV_CODEC_ID_MJPEG, HeifName("jpgC")},
    {HeifName("j2k1"), AV_CODEC_ID_JPEG2000, HeifName("j2kH")},
};

// Null when an image is not coded itself, or in a way we do not know.
const CodedType* FindCodedType(const HeifItem& item) noexcept
{
    const auto* found = std::ranges::find(kCodedTypes, item.type, &CodedType::type);
    return found != std::end(kCodedTypes) ? found : nullptr;
}

bool IsTransformed(const HeifItem& item) noexcept
{
    return item.Find(HeifName("clap")) || item.Find(HeifName("irot")) || item.Find(HeifName("imir"));
}

// Decodes pictures that do not depend on each other, one after the other.
class PictureDecoder
{
public:
    explicit PictureDecoder(int threads) : m_threads(threads) {}

    // Returns null when the data is damaged.
    FramePtr Decode(const CodedPicture& picture)
    {
        if (!picture.isComplete && m_threads > 1)
        {
            // Several threads begin at several places, and give up when one of these is missing.
            m_threads = 1;
            m_context.reset();
        }
        if (!m_context || !IsConfiguredFor(picture))
        {
            Open(picture);
        }
        else
        {
            avcodec_flush_buffers(m_context.get());
        }
        FramePtr result;
        int layers = 0;
        const auto receive = [&] {
            FramePtr frame = AllocateFrame();
            while (avcodec_receive_frame(m_context.get(), frame.get()) >= 0)
            {
                const bool isWanted = frame->pts == static_cast<int64_t>(picture.packets.size()) - 1;
                if (isWanted && (picture.layer < 0 || layers++ <= picture.layer))
                {
                    result = std::exchange(frame, AllocateFrame());
                }
            }
        };
        for (size_t i = 0; i < picture.packets.size(); ++i)
        {
            PacketPtr packet = ClonePacket(*picture.packets[i]);
            packet->pts = packet->dts = static_cast<int64_t>(i);
            if (avcodec_send_packet(m_context.get(), packet.get()) >= 0)
            {
                receive();
            }
        }
        if (avcodec_send_packet(m_context.get(), nullptr) >= 0)
        {
            receive();
        }
        if (result)
        {
            Complete(*result, picture.codec, picture.color);
        }
        return result;
    }

private:
    bool IsConfiguredFor(const CodedPicture& picture) const noexcept
    {
        return m_context->codec_id == picture.codec && m_operatingPoint == picture.operatingPoint &&
               m_layer == picture.layer &&
               std::ranges::equal(std::span(m_context->extradata, static_cast<size_t>(m_context->extradata_size)),
                                  picture.configuration);
    }

    void Open(const CodedPicture& picture)
    {
        const AVCodec* codec = picture.codec == AV_CODEC_ID_AV1 ? avcodec_find_decoder_by_name("libdav1d")
                                                                : avcodec_find_decoder(picture.codec);
        THROW_HR_IF_NULL(WINCODEC_ERR_UNSUPPORTEDOPERATION, codec);
        m_context.reset(avcodec_alloc_context3(codec));
        THROW_IF_NULL_ALLOC(m_context.get());
        const std::vector<uint8_t>& configuration = picture.configuration;
        m_context->extradata = static_cast<uint8_t*>(av_mallocz(configuration.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        THROW_IF_NULL_ALLOC(m_context->extradata);
        std::ranges::copy(configuration, m_context->extradata);
        m_context->extradata_size = static_cast<int>(configuration.size());
        m_context->thread_count = m_threads;
        m_context->thread_type = FF_THREAD_SLICE;
        m_operatingPoint = picture.operatingPoint;
        m_layer = picture.layer;
        if (picture.codec == AV_CODEC_ID_AV1)
        {
            ThrowIfAvFailed(av_opt_set_int(m_context->priv_data, "oppoint", picture.operatingPoint, 0));
            ThrowIfAvFailed(av_opt_set_int(m_context->priv_data, "alllayers", picture.layer >= 0, 0));
        }
        ThrowIfAvFailed(avcodec_open2(m_context.get(), codec, nullptr));
    }

    static void Complete(AVFrame& frame, AVCodecID codec, const ColorDescription& color)
    {
        // These formats are the same as others, except that they say something about the range.
        constexpr std::pair<AVPixelFormat, AVPixelFormat> kFullRange[] = {
            {AV_PIX_FMT_YUVJ420P, AV_PIX_FMT_YUV420P},
            {AV_PIX_FMT_YUVJ422P, AV_PIX_FMT_YUV422P},
            {AV_PIX_FMT_YUVJ444P, AV_PIX_FMT_YUV444P},
        };
        for (const auto& [full, plain] : kFullRange)
        {
            if (frame.format == full)
            {
                frame.format = plain;
                frame.color_range = AVCOL_RANGE_JPEG;
            }
        }
        // The codecs for films put the colours to the left of the pixels if nothing else is said. Nobody who makes
        // photos thinks of that. They are between the pixels, as in JPEG, and old iPhones even say so.
        if (frame.chroma_location == AVCHROMA_LOC_LEFT && codec != AV_CODEC_ID_AV1)
        {
            frame.chroma_location = AVCHROMA_LOC_CENTER;
        }
        const ColorDescription own{frame.color_primaries, frame.color_trc, frame.colorspace, frame.color_range,
                                   frame.chroma_location};
        const ColorDescription complete = color.CompletedBy(own);
        frame.color_primaries = complete.primaries;
        frame.color_trc = complete.transfer;
        frame.colorspace = complete.matrix;
        frame.color_range = complete.range;
    }

    CodecContextPtr m_context;
    int m_threads;
    int m_operatingPoint = 0;
    int m_layer = -1;
};

// Null stands for a picture that could not be decoded. Throws when there is no other one.
std::vector<FramePtr> DecodeAll(std::span<const CodedPicture> pictures)
{
    std::vector<FramePtr> frames(pictures.size());
    const size_t processors = std::max(1u, std::thread::hardware_concurrency());
    const size_t workers = std::min({pictures.size(), processors, kMaxThreads});
    std::atomic<size_t> next{0};
    std::atomic<HRESULT> failure{S_OK};
    const auto work = [&] {
        try
        {
            PictureDecoder decoder(pictures.size() == 1 ? static_cast<int>(std::min(processors, kMaxThreads)) : 1);
            for (size_t i = next++; i < pictures.size(); i = next++)
            {
                frames[i] = decoder.Decode(pictures[i]);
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

// Copies a tile to its place, without the parts that lie outside of the picture.
void PlaceTile(const AVFrame& tile, AVFrame& canvas, int left, int top)
{
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(canvas.format));
    if (!descriptor || left >= canvas.width || top >= canvas.height || tile.format != canvas.format)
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

// Lays a picture on another one, which may be transparent too.
void Overlay(const Picture& picture, Picture& canvas, int left, int top)
{
    const int beginX = std::max(0, left);
    const int endX = static_cast<int>(std::min<int64_t>(canvas.width, int64_t{left} + picture.width));
    const int beginY = std::max(0, top);
    const int endY = static_cast<int>(std::min<int64_t>(canvas.height, int64_t{top} + picture.height));
    if (beginX >= endX)
    {
        return;
    }
    for (int y = beginY; y < endY; ++y)
    {
        const uint8_t* source =
            picture.pixels.data() + size_t{4} * (size_t{1} * (y - top) * picture.width + (beginX - left));
        uint8_t* target = canvas.pixels.data() + size_t{4} * (size_t{1} * y * canvas.width + beginX);
        for (int x = beginX; x < endX; ++x, source += 4, target += 4)
        {
            const int above = source[3];
            const int below = target[3] * (255 - above) / 255; // what shines through
            const int opacity = above + below;
            for (int i = 0; i < 3 && opacity > 0; ++i)
            {
                target[i] = static_cast<uint8_t>((source[i] * above + target[i] * below + opacity / 2) / opacity);
            }
            target[3] = static_cast<uint8_t>(opacity);
        }
    }
}

FramePtr ToFrame(const Picture& picture)
{
    FramePtr frame = AllocateFrame();
    frame->format = picture.hasAlpha ? AV_PIX_FMT_BGRA : AV_PIX_FMT_BGR0;
    frame->width = picture.width;
    frame->height = picture.height;
    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    av_image_copy_plane(frame->data[0], frame->linesize[0], picture.pixels.data(), 4 * picture.width, 4 * picture.width,
                        picture.height);
    return frame;
}

// Changes the size of a picture whose brightness is all that matters.
FramePtr Resize(const AVFrame& frame, int width, int height)
{
    ScalerPtr scaler(sws_alloc_context());
    THROW_IF_NULL_ALLOC(scaler.get());
    scaler->flags = SWS_BILINEAR;
    FramePtr source(av_frame_clone(&frame));
    THROW_IF_NULL_ALLOC(source.get());
    source->color_primaries = AVCOL_PRI_UNSPECIFIED;
    source->color_trc = AVCOL_TRC_UNSPECIFIED;
    source->colorspace = AVCOL_SPC_UNSPECIFIED;
    FramePtr target = AllocateFrame();
    ThrowIfAvFailed(av_frame_copy_props(target.get(), source.get()));
    target->format = frame.format;
    target->width = width;
    target->height = height;
    ThrowIfAvFailed(av_frame_get_buffer(target.get(), 0));
    ThrowIfAvFailed(sws_scale_frame(scaler.get(), target.get(), source.get()));
    return target;
}

ColorDescription ReadColors(const HeifItem& item)
{
    for (const HeifBox& property : item.properties)
    {
        HeifBoxReader content(property.data);
        if (property.name == HeifName("colr") && content.Number(4) == HeifName("nclx"))
        {
            ColorDescription color;
            color.primaries = static_cast<AVColorPrimaries>(content.Number(2));
            color.transfer = static_cast<AVColorTransferCharacteristic>(content.Number(2));
            color.matrix = static_cast<AVColorSpace>(content.Number(2));
            color.range = (content.Number(1) & 0x80) != 0 ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
            return color;
        }
    }
    return {};
}

// How many bytes there are for the length of a unit, or none when the data does not consist of units.
size_t LengthSizeOf(const CodedPicture& picture) noexcept
{
    const std::vector<uint8_t>& configuration = picture.configuration;
    switch (picture.codec)
    {
    case AV_CODEC_ID_HEVC:
        return configuration.size() > 21 ? (configuration[21] & 3) + size_t{1} : 0;
    case AV_CODEC_ID_H264:
        return configuration.size() > 4 ? (configuration[4] & 3) + size_t{1} : 0;
    default:
        return 0;
    }
}

// Decoders refuse everything when a single unit is not complete. So this one ends where the data does, and what is
// behind the last one is left out. Returns whether all of them were complete.
bool RepairUnits(std::vector<uint8_t>& data, size_t lengthSize) noexcept
{
    size_t place = 0;
    while (data.size() - place > lengthSize)
    {
        size_t length = 0;
        for (size_t i = 0; i < lengthSize; ++i)
        {
            length = length << 8 | data[place + i];
        }
        const size_t available = data.size() - place - lengthSize;
        if (length == 0)
        {
            break;
        }
        if (length > available)
        {
            for (size_t i = 0; i < lengthSize; ++i)
            {
                data[place + i] = static_cast<uint8_t>(available >> 8 * (lengthSize - 1 - i));
            }
            return false;
        }
        place += lengthSize + length;
    }
    data.resize(place);
    return true;
}

// Finds the beginning of the TIFF header. A number in front of it should tell where that is, but not all do.
std::span<uint8_t> FindTiff(std::span<uint8_t> exif) noexcept
{
    constexpr std::string_view kBeginnings[] = {std::string_view("II*\0", 4), std::string_view("MM\0*", 4)};
    constexpr size_t kLongestPrefix = 64;
    for (size_t place = 0; place + 8 <= exif.size() && place < kLongestPrefix; ++place)
    {
        const std::string_view text(reinterpret_cast<const char*>(exif.data()) + place, 4);
        if (std::ranges::find(kBeginnings, text) != std::end(kBeginnings))
        {
            return exif.subspan(place);
        }
    }
    return {};
}

// The properties of the image say how to turn it, and it is done. Nobody may do it again.
void ForgetOrientation(std::span<uint8_t> tiff) noexcept
{
    const bool isLittleEndian = tiff[0] == 'I';
    const auto number = [&](size_t place, size_t size) {
        uint32_t value = 0;
        for (size_t i = 0; i < size; ++i)
        {
            value |= uint32_t{tiff[place + i]} << 8 * (isLittleEndian ? i : size - 1 - i);
        }
        return value;
    };
    constexpr uint32_t kOrientation = 0x0112;
    constexpr size_t kEntrySize = 12;
    const size_t directory = number(4, 4);
    if (directory > tiff.size() - 2)
    {
        return;
    }
    const size_t count = number(directory, 2);
    for (size_t entry = directory + 2; entry < directory + 2 + count * kEntrySize; entry += kEntrySize)
    {
        if (entry + kEntrySize > tiff.size())
        {
            return;
        }
        if (number(entry, 2) == kOrientation)
        {
            tiff[entry + 8] = isLittleEndian ? 1 : 0;
            tiff[entry + 9] = isLittleEndian ? 0 : 1;
        }
    }
}

} // namespace

bool IsHeif(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    return text.size() >= 12 && text.substr(4, 4) == "ftyp" &&
           std::ranges::find(kHeifBrands, text.substr(8, 4)) != std::ranges::end(kHeifBrands);
}

// --- What is to be seen --------------------------------------------------------------------------------------------

HeifReader::Size HeifReader::View::Upright() const noexcept
{
    return orientation.SwapsSides() ? Size{visible.height, visible.width} : visible;
}

// The aperture is described by its size, and by how far its centre is away from that of the picture.
void HeifReader::View::Cut(HeifBoxReader aperture)
{
    const auto fraction = [&] {
        const double numerator = aperture.Signed32();
        const double denominator = aperture.Signed32();
        return denominator != 0 ? numerator / denominator : 0;
    };
    const Size whole = Upright();
    const double width = fraction();
    const double height = fraction();
    const double x = std::round((whole.width - width) / 2 + fraction());
    const double y = std::round((whole.height - height) / 2 + fraction());
    const double right = whole.width - x - std::round(width);
    const double bottom = whole.height - y - std::round(height);
    if (width < 1 || height < 1 || x < 0 || y < 0 || right < 0 || bottom < 0)
    {
        return; // the whole picture is better than none
    }
    // The sides are those of the picture after it has been turned, if it is cut later.
    if (orientation.SwapsSides())
    {
        left += static_cast<int>(orientation.yx > 0 ? y : bottom);
        top += static_cast<int>(orientation.xy > 0 ? x : right);
        visible = {static_cast<int>(std::round(height)), static_cast<int>(std::round(width))};
    }
    else
    {
        left += static_cast<int>(orientation.xx > 0 ? x : right);
        top += static_cast<int>(orientation.yy > 0 ? y : bottom);
        visible = {static_cast<int>(std::round(width)), static_cast<int>(std::round(height))};
    }
}

// Only cuts the picture. Turning it is left to RenderPicture().
void HeifReader::View::Apply(AVFrame& frame) const
{
    // Decoders may deliver more than was announced, because the size of coded pictures has to be a multiple of 8.
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, frame.width < stored.width || frame.height < stored.height);
    frame.crop_left = static_cast<size_t>(left);
    frame.crop_top = static_cast<size_t>(top);
    frame.crop_right = static_cast<size_t>(frame.width - left - visible.width);
    frame.crop_bottom = static_cast<size_t>(frame.height - top - visible.height);
    ThrowIfAvFailed(av_frame_apply_cropping(&frame, AV_FRAME_CROP_UNALIGNED));
}

HeifReader::Size HeifReader::StoredSize(const HeifItem& item, int depth)
{
    Size size;
    if (FindCodedType(item))
    {
        const HeifBox* property = item.Find(HeifName("ispe"));
        THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, property);
        HeifBoxReader content(property->data);
        content.Number(4); // version and flags
        size.width = content.Signed32();
        size.height = content.Signed32();
    }
    else if (item.type == HeifName("grid") || item.type == HeifName("iovl"))
    {
        size = ArrangementOf(item, depth).size;
    }
    else
    {
        size = ViewOf(SourceOf(item, depth), depth + 1).Upright();
    }
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, av_image_check_size(static_cast<unsigned>(size.width),
                                                           static_cast<unsigned>(size.height), 0, nullptr) < 0);
    return size;
}

HeifReader::View HeifReader::ViewOf(const HeifItem& item, int depth)
{
    View view{.stored = StoredSize(item, depth)};
    view.visible = view.stored;
    for (const HeifBox& property : item.properties)
    {
        HeifBoxReader content(property.data);
        switch (property.name)
        {
        case HeifName("clap"):
            view.Cut(content);
            break;
        case HeifName("irot"):
        {
            const auto counterclockwise = static_cast<uint32_t>(content.Number(1) & 3) * 90;
            view.orientation = view.orientation.Then(Orientation::FromVideoRotation(360 - counterclockwise));
            break;
        }
        case HeifName("imir"):
        {
            const bool isLeftForRight = (content.Number(1) & 1) != 0;
            view.orientation =
                view.orientation.Then(isLeftForRight ? Orientation{-1, 0, 0, 1} : Orientation{1, 0, 0, -1});
            break;
        }
        default:
            break;
        }
    }
    return view;
}

// --- Images that are made of others --------------------------------------------------------------------------------

// The one that is shown in a different way: turned, or with more contrast on a better screen, which we leave out.
const HeifItem& HeifReader::SourceOf(const HeifItem& item, int depth) const
{
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, item.type != HeifName("iden") && item.type != HeifName("tmap"));
    const auto sources = m_file.TargetsOf(item, HeifName("dimg"));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, sources.empty() || !sources.front() || depth >= kDeepest);
    return *sources.front();
}

HeifReader::Arrangement HeifReader::ArrangementOf(const HeifItem& item, int depth)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, depth >= kDeepest);
    const std::vector<uint8_t> data = m_file.ReadData(item);
    const auto items = m_file.TargetsOf(item, HeifName("dimg"));
    HeifBoxReader reader(data);
    reader.Number(1); // version
    const size_t numberSize = (reader.Number(1) & 1) == 0 ? 2 : 4;
    const auto number = [&] { return static_cast<int>(static_cast<uint32_t>(reader.Number(numberSize))); };
    Arrangement arrangement;
    if (item.type == HeifName("grid"))
    {
        const size_t rows = static_cast<size_t>(reader.Number(1)) + 1;
        const size_t columns = static_cast<size_t>(reader.Number(1)) + 1;
        arrangement.size.width = number();
        arrangement.size.height = number();
        const auto first = std::ranges::find_if(items, [](const HeifItem* each) { return each != nullptr; });
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, first == items.end());
        const Size tile = ViewOf(**first, depth + 1).Upright(); // all have the same
        for (size_t i = 0; i < std::min(items.size(), rows * columns); ++i)
        {
            arrangement.places.push_back(
                {items[i], static_cast<int>(i % columns) * tile.width, static_cast<int>(i / columns) * tile.height});
        }
    }
    else
    {
        for (const size_t channel : {2, 1, 0, 3})
        {
            arrangement.background[channel] = static_cast<uint8_t>(reader.Number(2) >> 8);
        }
        arrangement.size.width = number();
        arrangement.size.height = number();
        for (const HeifItem* each : items)
        {
            const int x = number();
            const int y = number();
            const bool isShort = numberSize == 2;
            arrangement.places.push_back(
                {each, isShort ? static_cast<int16_t>(x) : x, isShort ? static_cast<int16_t>(y) : y});
        }
    }
    std::erase_if(arrangement.places, [](const Arrangement::Place& place) { return !place.item; });
    return arrangement;
}

// Another image, whose brightness says how opaque this one is.
const HeifItem* HeifReader::OpacityOf(const HeifItem& item) const
{
    for (const HeifItem* each : m_file.SourcesOf(item, HeifName("auxl")))
    {
        if (const HeifBox* kind = each->Find(HeifName("auxC")))
        {
            const std::string_view text(reinterpret_cast<const char*>(kind->data.data()), kind->data.size());
            const bool isOpacity = text.find("urn:mpeg:mpegB:cicp:systems:auxiliary:alpha") != text.npos ||
                                   text.find("urn:mpeg:hevc:2015:auxid:1") != text.npos ||
                                   text.find("urn:mpeg:avc:2015:auxid:1") != text.npos;
            if (isOpacity && (FindCodedType(*each) || each->type == HeifName("grid")))
            {
                return each;
            }
        }
    }
    return nullptr;
}

bool HeifReader::HasAlpha(const HeifItem& item, int depth)
{
    if (OpacityOf(item))
    {
        return true;
    }
    if (FindCodedType(item))
    {
        return false;
    }
    if (item.type == HeifName("grid"))
    {
        const auto tiles = m_file.TargetsOf(item, HeifName("dimg"));
        return std::ranges::any_of(tiles, [&](const HeifItem* tile) { return tile && OpacityOf(*tile); });
    }
    if (item.type == HeifName("iovl"))
    {
        return ArrangementOf(item, depth).background[3] != 255;
    }
    return HasAlpha(SourceOf(item, depth), depth + 1);
}

std::vector<uint8_t> HeifReader::ProfileOf(const HeifItem& item, int depth) const
{
    for (const HeifBox& property : item.properties)
    {
        if (property.name == HeifName("colr"))
        {
            HeifBoxReader content(property.data);
            const uint64_t kind = content.Number(4);
            if (kind == HeifName("prof") || kind == HeifName("rICC"))
            {
                return {content.Rest().begin(), content.Rest().end()};
            }
        }
    }
    const auto sources = m_file.TargetsOf(item, HeifName("dimg"));
    return depth < kDeepest && !sources.empty() && sources.front() ? ProfileOf(*sources.front(), depth + 1)
                                                                   : std::vector<uint8_t>();
}

std::vector<uint8_t> HeifReader::ExifOf(const HeifItem& item)
{
    for (const HeifItem* each : m_file.SourcesOf(item, HeifName("cdsc")))
    {
        if (each->type == HeifName("Exif"))
        {
            std::vector<uint8_t> data = m_file.ReadData(*each);
            if (const std::span<uint8_t> tiff = FindTiff(data); !tiff.empty())
            {
                ForgetOrientation(tiff);
                return {tiff.begin(), tiff.end()};
            }
        }
    }
    return {};
}

// --- Reading the file ----------------------------------------------------------------------------------------------

HeifReader::HeifReader(std::unique_ptr<InputStream> input) : m_input(std::move(input)), m_file(*m_input)
{
    m_primary = m_file.Primary();
    if (!m_primary)
    {
        OpenFilm();
        return;
    }
    m_view = ViewOf(*m_primary, 0);
    m_hasAlpha = HasAlpha(*m_primary, 0);
    m_iccProfile = ProfileOf(*m_primary, 0);
    try
    {
        m_exif = ExifOf(*m_primary);
    }
    CATCH_LOG(); // a photo without a date is better than no photo
}

// There are also films in files of this kind. The first picture stands for all.
void HeifReader::OpenFilm()
{
    avio_seek(m_input->Context(), 0, SEEK_SET);
    const FormatContextPtr context = OpenContainer(*m_input, L"image.heic");
    const int index = av_find_best_stream(context.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, index < 0);
    const AVCodecParameters& parameters = *context->streams[index]->codecpar;
    m_film.codec = parameters.codec_id;
    m_film.configuration.assign(parameters.extradata, parameters.extradata + parameters.extradata_size);
    m_film.color = {parameters.color_primaries, parameters.color_trc, parameters.color_space, parameters.color_range,
                    parameters.chroma_location};
    PacketPtr packet = AllocatePacket();
    bool isShown = false; // the first ones may only be there for the others
    while (!isShown && av_read_frame(context.get(), packet.get()) >= 0)
    {
        if (packet->stream_index == index)
        {
            isShown = (packet->flags & AV_PKT_FLAG_DISCARD) == 0;
            m_film.packets.push_back(std::exchange(packet, AllocatePacket()));
        }
        else
        {
            av_packet_unref(packet.get());
        }
    }
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_film.packets.empty() || parameters.width <= 0 || parameters.height <= 0);
    m_view.stored = m_view.visible = {parameters.width, parameters.height};
    const AVPacketSideData* matrix =
        av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (matrix)
    {
        m_view.orientation = Orientation::FromDisplayMatrix(
            {reinterpret_cast<const int32_t*>(matrix->data), matrix->size / sizeof(int32_t)});
    }
}

CodedPicture HeifReader::ReadPicture(const HeifItem& item)
{
    const CodedType& type = *FindCodedType(item);
    CodedPicture picture{.codec = type.codec, .color = ReadColors(item)};
    if (const HeifBox* property = item.Find(type.configuration))
    {
        constexpr size_t kVersionAndFlags = 4;
        const auto data = property->data;
        const bool hasVersion = type.codec == AV_CODEC_ID_VVC && data.size() > kVersionAndFlags;
        const auto configuration = hasVersion ? data.subspan(kVersionAndFlags) : data;
        picture.configuration.assign(configuration.begin(), configuration.end());
    }
    if (const HeifBox* property = item.Find(HeifName("a1op")))
    {
        picture.operatingPoint = static_cast<int>(HeifBoxReader(property->data).Number(1) & 31);
    }
    if (const HeifBox* property = item.Find(HeifName("lsel")))
    {
        constexpr uint64_t kAllLayers = 0xffff;
        const uint64_t layer = HeifBoxReader(property->data).Number(2);
        picture.layer = layer != kAllLayers ? static_cast<int>(layer) : -1;
    }

    // JPEG pictures may share their beginning.
    std::vector<uint8_t> beginning;
    if (type.codec == AV_CODEC_ID_MJPEG)
    {
        beginning.swap(picture.configuration);
    }
    auto items = m_file.TargetsOf(item, HeifName("pred"));
    items.push_back(&item);
    for (const HeifItem* each : items)
    {
        THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, each);
        std::vector<uint8_t> data = m_file.ReadData(*each);
        if (const size_t lengthSize = LengthSizeOf(picture))
        {
            picture.isComplete = RepairUnits(data, lengthSize) && picture.isComplete;
        }
        PacketPtr packet = AllocatePacket();
        ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(beginning.size() + data.size())));
        std::ranges::copy(data, std::ranges::copy(beginning, packet->data).out);
        packet->flags |= AV_PKT_FLAG_KEY;
        picture.packets.push_back(std::move(packet));
    }
    return picture;
}

// --- Decoding ------------------------------------------------------------------------------------------------------

FramePtr HeifReader::DecodeTiles(const HeifItem& grid, const Arrangement& arrangement)
{
    std::vector<CodedPicture> pictures;
    for (const Arrangement::Place& place : arrangement.places)
    {
        pictures.push_back(ReadPicture(*place.item));
    }
    const std::vector<FramePtr> frames = DecodeAll(pictures);

    const AVFrame& model = **std::ranges::find_if(frames, [](const FramePtr& frame) { return frame != nullptr; });
    FramePtr canvas = AllocateFrame();
    ThrowIfAvFailed(av_frame_copy_props(canvas.get(), &model));
    canvas->format = model.format;
    canvas->width = arrangement.size.width;
    canvas->height = arrangement.size.height;
    ThrowIfAvFailed(av_frame_get_buffer(canvas.get(), 0));
    const ptrdiff_t strides[4] = {canvas->linesize[0], canvas->linesize[1], canvas->linesize[2], canvas->linesize[3]};
    av_image_fill_black(canvas->data, strides, static_cast<AVPixelFormat>(canvas->format), canvas->color_range,
                        canvas->width, canvas->height);
    for (size_t i = 0; i < frames.size(); ++i)
    {
        if (frames[i])
        {
            PlaceTile(*frames[i], *canvas, arrangement.places[i].left, arrangement.places[i].top);
        }
    }
    const ColorDescription color = ReadColors(grid).CompletedBy(
        {canvas->color_primaries, canvas->color_trc, canvas->colorspace, canvas->color_range, canvas->chroma_location});
    canvas->color_primaries = color.primaries;
    canvas->color_trc = color.transfer;
    canvas->colorspace = color.matrix;
    canvas->color_range = color.range;
    return canvas;
}

Picture HeifReader::Arrange(const Arrangement& arrangement, bool hasAlpha, int depth)
{
    Picture canvas{.width = arrangement.size.width, .height = arrangement.size.height, .hasAlpha = hasAlpha};
    canvas.pixels.resize(size_t{4} * canvas.width * canvas.height);
    for (size_t i = 0; i < canvas.pixels.size(); ++i)
    {
        canvas.pixels[i] = arrangement.background[i % 4];
    }
    for (const Arrangement::Place& place : arrangement.places)
    {
        Overlay(Render(*place.item, 0, depth + 1), canvas, place.left, place.top);
    }
    return canvas;
}

// The image as it is stored, or put together from others.
FramePtr HeifReader::DecodeStored(const HeifItem& item, int depth)
{
    if (FindCodedType(item))
    {
        const CodedPicture picture = ReadPicture(item);
        return std::move(DecodeAll({&picture, 1}).front());
    }
    if (item.type != HeifName("grid") && item.type != HeifName("iovl"))
    {
        return ToFrame(Render(SourceOf(item, depth), 0, depth + 1));
    }
    const Arrangement arrangement = ArrangementOf(item, depth);
    const bool isPlain = std::ranges::all_of(arrangement.places, [&](const Arrangement::Place& place) {
        return FindCodedType(*place.item) && !IsTransformed(*place.item) && !OpacityOf(*place.item);
    });
    return item.type == HeifName("grid") && isPlain ? DecodeTiles(item, arrangement)
                                                    : ToFrame(Arrange(arrangement, HasAlpha(item, depth), depth));
}

// Does the same with the opacity of an image as with the image.
FramePtr HeifReader::DecodeOpacity(const HeifItem& item, const View& view, int depth)
{
    View own{.stored = StoredSize(item, depth)};
    own.visible = own.stored;
    FramePtr opacity = DecodeStored(item, depth);
    own.Apply(*opacity);
    if (item.type != HeifName("av01"))
    {
        opacity->color_range = AVCOL_RANGE_JPEG; // only AV1 always says it
    }
    if (own.stored != view.stored)
    {
        opacity = Resize(*opacity, view.stored.width, view.stored.height);
    }
    view.Apply(*opacity);
    return opacity;
}

Picture HeifReader::Render(const HeifItem& item, int maxSize, int depth)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, ++m_rendered > kMostImages);
    const View view = ViewOf(item, depth);
    FramePtr frame = DecodeStored(item, depth);
    view.Apply(*frame);

    FramePtr opacity;
    bool isPremultiplied = false;
    if (const HeifItem* source = OpacityOf(item))
    {
        try
        {
            opacity = DecodeOpacity(*source, view, depth);
            const auto multipliers = m_file.TargetsOf(item, HeifName("prem"));
            isPremultiplied = std::ranges::find(multipliers, source) != multipliers.end();
        }
        CATCH_LOG(); // the picture alone is better than nothing
    }
    return RenderPicture(*frame, {.orientation = view.orientation,
                                  .alpha = opacity.get(),
                                  .isPremultiplied = isPremultiplied,
                                  .maxSize = maxSize,
                                  .isStillImage = true,
                                  .hasProfile = !m_iccProfile.empty()});
}

// Phones also store a small version of a photo. For a thumbnail, that saves decoding dozens of tiles. It has to be a
// bit larger, because it is not as sharp as the photo.
const HeifItem* HeifReader::FindPreview(int maxSize)
{
    const int minSize = maxSize + maxSize / 2;
    const HeifItem* best = nullptr;
    int bestSize = INT_MAX;
    for (const HeifItem* each : m_file.SourcesOf(*m_primary, HeifName("thmb")))
    {
        if (!FindCodedType(*each) || HasAlpha(*each, 0) != m_hasAlpha)
        {
            continue;
        }
        // Programs that turn or cut a photo may have forgotten about it. Some cameras add black bars.
        const View view = ViewOf(*each, 0);
        const Size upright = view.Upright();
        const int64_t width = int64_t{upright.width} * Height();
        const int64_t height = int64_t{upright.height} * Width();
        const bool hasSameShape = std::abs(width - height) <= std::max(width, height) / 50;
        const int size = std::max(upright.width, upright.height);
        if (hasSameShape && view.orientation == m_view.orientation && size >= minSize && size < bestSize)
        {
            best = each;
            bestSize = size;
        }
    }
    return best;
}

Picture HeifReader::Decode(int maxSize)
{
    m_rendered = 0;
    if (m_primary && maxSize > 0)
    {
        try
        {
            if (const HeifItem* preview = FindPreview(maxSize))
            {
                return Render(*preview, maxSize, 0);
            }
        }
        CATCH_LOG(); // then it takes a bit longer
    }
    if (m_primary)
    {
        return Render(*m_primary, maxSize, 0);
    }
    const FramePtr frame = std::move(DecodeAll({&m_film, 1}).front());
    m_view.Apply(*frame);
    return RenderPicture(*frame, {.orientation = m_view.orientation, .maxSize = maxSize});
}

} // namespace lc
