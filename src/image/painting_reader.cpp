#include "pch.h"

#include "image/painting_reader.h"
#include "image/color_profile.h"

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <shlwapi.h>
#include <wincodec.h>
#include <zlib.h>

namespace lc
{
namespace
{

struct Entry
{
    std::string name;
    int method = 0;
    uint32_t packedSize = 0;
    uint32_t size = 0;
    int64_t place = 0; // of its header
};

std::vector<uint8_t> ReadAt(AVIOContext* file, int64_t place, size_t size)
{
    std::vector<uint8_t> data(size);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                avio_seek(file, place, SEEK_SET) < 0 ||
                    avio_read(file, data.data(), static_cast<int>(size)) != static_cast<int>(size));
    return data;
}

// The list of what is in an archive is at its end.
std::vector<Entry> ReadEntries(AVIOContext* file)
{
    constexpr size_t kEndSize = 22;
    constexpr size_t kLongestRemark = 65535;
    constexpr size_t kLongestList = 16 * 1024 * 1024;
    constexpr std::string_view kEndName("PK\5\6", 4);
    const int64_t size = avio_size(file);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size < static_cast<int64_t>(kEndSize));
    const auto tail = static_cast<size_t>(std::min<int64_t>(size, kEndSize + kLongestRemark));
    const std::vector<uint8_t> rest = ReadAt(file, size - static_cast<int64_t>(tail), tail);
    const auto end = std::ranges::find_end(rest, kEndName);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, rest.end() - end.begin() < static_cast<ptrdiff_t>(kEndSize));
    const uint32_t length = AV_RL32(&end.begin()[12]);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length > kLongestList);
    const std::vector<uint8_t> list = ReadAt(file, AV_RL32(&end.begin()[16]), length);

    constexpr size_t kHeader = 46;
    std::vector<Entry> entries;
    for (size_t place = 0; place + kHeader <= list.size();)
    {
        const uint8_t* const header = list.data() + place;
        const size_t nameLength = AV_RL16(header + 28);
        if (AV_RL32(header) != MKTAG('P', 'K', 1, 2) || nameLength > list.size() - place - kHeader)
        {
            break;
        }
        entries.push_back({
            .name = std::string(reinterpret_cast<const char*>(header) + kHeader, nameLength),
            .method = AV_RL16(header + 10),
            .packedSize = AV_RL32(header + 20),
            .size = AV_RL32(header + 24),
            .place = AV_RL32(header + 42),
        });
        place += kHeader + nameLength + AV_RL16(header + 30) + AV_RL16(header + 32);
    }
    return entries;
}

std::vector<uint8_t> Extract(AVIOContext* file, const Entry& entry)
{
    constexpr int kStored = 0;
    constexpr int kDeflated = 8;
    constexpr size_t kHeader = 30;
    constexpr uint32_t kLargest = 1024 * 1024 * 1024;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, entry.packedSize > avio_size(file) || entry.size > kLargest);
    const std::vector<uint8_t> header = ReadAt(file, entry.place, kHeader);
    const int64_t begin =
        entry.place + static_cast<int64_t>(kHeader) + AV_RL16(header.data() + 26) + AV_RL16(header.data() + 28);
    std::vector<uint8_t> packed = ReadAt(file, begin, entry.packedSize);
    if (entry.method == kStored)
    {
        return packed;
    }
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, entry.method != kDeflated);
    std::vector<uint8_t> data(entry.size);
    z_stream stream{};
    THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&stream, -MAX_WBITS) != Z_OK);
    const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
    stream.next_in = packed.data();
    stream.avail_in = static_cast<uInt>(packed.size());
    stream.next_out = data.data();
    stream.avail_out = static_cast<uInt>(data.size());
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, inflate(&stream, Z_FINISH) != Z_STREAM_END);
    return data;
}

} // namespace

PaintingReader::PaintingReader(std::unique_ptr<InputStream> input)
{
    AVIOContext* const file = input->Context();
    const std::vector<Entry> entries = ReadEntries(file);
    const Entry* found = nullptr;
    for (const std::string_view name : {"mergedimage.png", "preview.png", "Thumbnails/thumbnail.png"}) // the best first
    {
        const auto entry = std::ranges::find(entries, name, &Entry::name);
        found = found || entry == entries.end() ? found : &*entry;
    }
    THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, found);
    const std::vector<uint8_t> data = Extract(file, *found);
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);

    const auto decoder = wil::CoCreateInstance<IWICBitmapDecoder>(CLSID_WICPngDecoder);
    THROW_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    THROW_IF_FAILED(decoder->GetFrame(0, &frame));
    UINT width = 0;
    UINT height = 0;
    THROW_IF_FAILED(frame->GetSize(&width, &height));
    THROW_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE,
                width == 0 || height == 0 || width > INT16_MAX * 4u || height > INT16_MAX * 4u);
    m_width = static_cast<int>(width);
    m_height = static_cast<int>(height);

    const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    WICPixelFormatGUID format{};
    THROW_IF_FAILED(frame->GetPixelFormat(&format));
    wil::com_ptr<IWICComponentInfo> component;
    THROW_IF_FAILED(factory->CreateComponentInfo(format, &component));
    BOOL isTransparent = FALSE;
    THROW_IF_FAILED(component.query<IWICPixelFormatInfo2>()->SupportsTransparency(&isTransparent));
    m_hasAlpha = isTransparent != FALSE;
    m_frame = std::move(frame);
    try
    {
        ReadProfile(factory.get());
    }
    CATCH_LOG(); // slightly wrong colours are better than none
}

PaintingReader::~PaintingReader() = default;

void PaintingReader::ReadProfile(IWICImagingFactory* factory)
{
    wil::com_ptr<IWICColorContext> context;
    THROW_IF_FAILED(factory->CreateColorContext(&context));
    IWICColorContext* contexts[] = {context.get()};
    UINT count = 0;
    THROW_IF_FAILED(m_frame->GetColorContexts(1, contexts, &count));
    WICColorContextType type = WICColorContextUninitialized;
    UINT size = 0;
    if (count == 0 || FAILED(context->GetType(&type)) || type != WICColorContextProfile ||
        FAILED(context->GetProfileBytes(0, nullptr, &size)))
    {
        return;
    }
    std::vector<uint8_t> profile(size);
    THROW_IF_FAILED(context->GetProfileBytes(size, profile.data(), &size));
    if (IsRgbProfile(profile))
    {
        m_iccProfile = std::move(profile);
    }
}

Picture PaintingReader::Decode(int maxSize)
{
    wil::com_ptr<IWICBitmapSource> converted;
    THROW_IF_FAILED(WICConvertBitmapSource(m_hasAlpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppBGR,
                                           m_frame.get(), &converted));
    const FramePtr frame = AllocateFrame();
    frame->format = m_hasAlpha ? AV_PIX_FMT_BGRA : AV_PIX_FMT_BGR0;
    frame->width = m_width;
    frame->height = m_height;
    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    THROW_IF_FAILED(converted->CopyPixels(nullptr, static_cast<UINT>(frame->linesize[0]),
                                          static_cast<UINT>(frame->linesize[0]) * m_height, frame->data[0]));
    return RenderPicture(*frame, {
                                     .maxSize = maxSize,
                                     .isStillImage = true,
                                     .hasProfile = !m_iccProfile.empty(),
                                 });
}

} // namespace lc
