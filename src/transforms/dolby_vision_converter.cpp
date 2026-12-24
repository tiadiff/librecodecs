#include "pch.h"

#include "transforms/dolby_vision_converter.h"
#include "common/log.h"
#include "transforms/dolby_vision_cpu.h"
#include "transforms/dolby_vision_shader.h"

namespace lc
{
namespace
{

bool HasTenBits(const AVFrame& frame) noexcept
{
    const auto format = frame.hw_frames_ctx
                            ? reinterpret_cast<const AVHWFramesContext*>(frame.hw_frames_ctx->data)->sw_format
                            : static_cast<AVPixelFormat>(frame.format);
    return format == AV_PIX_FMT_YUV420P10LE || format == AV_PIX_FMT_P010LE;
}

// Copies the visible part of a picture from the GPU to system memory.
FramePtr Fetch(const AVFrame& frame)
{
    // Only as much as the size of the picture says is copied, from the corner of the texture on.
    const FramePtr whole(av_frame_clone(&frame));
    THROW_IF_NULL_ALLOC(whole.get());
    const size_t left = frame.crop_left & ~size_t{1};
    const size_t top = frame.crop_top & ~size_t{1};
    whole->width += static_cast<int>(left);
    whole->height += static_cast<int>(top);
    FramePtr copy = AllocateFrame();
    ThrowIfAvFailed(av_hwframe_transfer_data(copy.get(), whole.get(), 0));
    copy->crop_left = left;
    copy->crop_top = top;
    copy->chroma_location = frame.chroma_location;
    ThrowIfAvFailed(av_frame_apply_cropping(copy.get(), AV_FRAME_CROP_UNALIGNED));
    return copy;
}

} // namespace

DolbyVisionConverter::DolbyVisionConverter() = default;
DolbyVisionConverter::~DolbyVisionConverter() = default;

void DolbyVisionConverter::SetDevice(ID3D11Device* device)
{
    m_device = device;
    m_shader.reset();
    m_result.reset();
}

void DolbyVisionConverter::Read(const AVFrame& frame)
{
    if (av_frame_get_side_data(&frame, AV_FRAME_DATA_DOVI_METADATA))
    {
        m_instructions = HasTenBits(frame) ? ReadDolbyVision(frame) : std::nullopt;
    }
}

const AVFrame& DolbyVisionConverter::Convert(const AVFrame& frame)
{
    THROW_HR_IF(E_UNEXPECTED, !m_instructions);
    if (frame.format != AV_PIX_FMT_D3D11)
    {
        ConvertInMemory(frame);
        return *m_result;
    }
    if (m_device)
    {
        try
        {
            if (!m_shader)
            {
                m_shader = std::make_unique<DolbyVisionShader>(m_device.get());
            }
            ID3D11Texture2D* texture = m_shader->Convert(frame, *m_instructions);
            m_result = AllocateFrame();
            m_result->format = AV_PIX_FMT_D3D11;
            m_result->width = frame.width;
            m_result->height = frame.height;
            m_result->data[0] = reinterpret_cast<uint8_t*>(texture);
            return *m_result;
        }
        catch (const wil::ResultException& error)
        {
            Log(LogLevel::Warning, "the GPU does not convert Dolby Vision: 0x%08lX", error.GetErrorCode());
            m_shader.reset();
            m_device.reset();
        }
    }
    ConvertInMemory(*Fetch(frame));
    return *m_result;
}

void DolbyVisionConverter::ConvertInMemory(const AVFrame& frame)
{
    if (!m_result || m_result->format != AV_PIX_FMT_YUV420P10LE || m_result->width != frame.width ||
        m_result->height != frame.height || !av_frame_is_writable(m_result.get()))
    {
        m_result = AllocateFrame();
        m_result->format = AV_PIX_FMT_YUV420P10LE;
        m_result->width = frame.width;
        m_result->height = frame.height;
        ThrowIfAvFailed(av_frame_get_buffer(m_result.get(), 0)); // with room behind each row
        m_result->color_primaries = kHdr10.primaries;
        m_result->color_trc = kHdr10.transfer;
        m_result->colorspace = kHdr10.matrix;
        m_result->color_range = kHdr10.range;
    }
    m_result->chroma_location = frame.chroma_location;
    ConvertDolbyVision(frame, *m_instructions, *m_result, m_buffer);
}

} // namespace lc
