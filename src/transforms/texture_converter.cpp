#include "pch.h"

#include "transforms/texture_converter.h"

namespace lc
{

TextureConverter::TextureConverter(ID3D11Device* device) : m_device(wil::com_query<ID3D11VideoDevice>(device))
{
    wil::com_ptr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    m_context = context.query<ID3D11VideoContext>();
}

bool TextureConverter::Supports(DXGI_FORMAT from, DXGI_FORMAT to)
{
    if (!m_enumerator)
    {
        Prepare(256, 256, 256, 256);
    }
    UINT input = 0;
    UINT output = 0;
    return SUCCEEDED(m_enumerator->CheckVideoProcessorFormat(from, &input)) &&
           SUCCEEDED(m_enumerator->CheckVideoProcessorFormat(to, &output)) &&
           (input & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT) != 0 &&
           (output & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT) != 0;
}

void TextureConverter::Prepare(int sourceWidth, int sourceHeight, int width, int height)
{
    const std::array<int, 4> sizes{sourceWidth, sourceHeight, width, height};
    if (m_processor && sizes == m_sizes)
    {
        return;
    }
    m_processor.reset();
    m_enumerator.reset();
    const D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{
        .InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE,
        .InputFrameRate = {1, 1},
        .InputWidth = static_cast<UINT>(sourceWidth),
        .InputHeight = static_cast<UINT>(sourceHeight),
        .OutputFrameRate = {1, 1},
        .OutputWidth = static_cast<UINT>(width),
        .OutputHeight = static_cast<UINT>(height),
        .Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL,
    };
    THROW_IF_FAILED(m_device->CreateVideoProcessorEnumerator(&content, m_enumerator.put()));
    THROW_IF_FAILED(m_device->CreateVideoProcessor(m_enumerator.get(), 0, m_processor.put()));
    // Only the number of bits and the size of the chroma change. The same colour space on both sides keeps the driver
    // from converting anything else, and the picture must not be "enhanced" either.
    const D3D11_VIDEO_PROCESSOR_COLOR_SPACE colorSpace{};
    m_context->VideoProcessorSetStreamColorSpace(m_processor.get(), 0, &colorSpace);
    m_context->VideoProcessorSetOutputColorSpace(m_processor.get(), &colorSpace);
    m_context->VideoProcessorSetStreamAutoProcessingMode(m_processor.get(), 0, FALSE);
    m_sizes = sizes;
}

void TextureConverter::Convert(const DecodedTexture& source, ID3D11Texture2D* target, UINT subresource, int width,
                               int height)
{
    D3D11_TEXTURE2D_DESC description{};
    source.texture->GetDesc(&description);
    Prepare(static_cast<int>(description.Width), static_cast<int>(description.Height), width, height);

    const D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDescription{
        .FourCC = 0,
        .ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D,
        .Texture2D = {.MipSlice = 0, .ArraySlice = source.slice},
    };
    wil::com_ptr<ID3D11VideoProcessorInputView> input;
    THROW_IF_FAILED(
        m_device->CreateVideoProcessorInputView(source.texture, m_enumerator.get(), &inputDescription, input.put()));
    const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDescription{
        .ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2DARRAY,
        .Texture2DArray = {.MipSlice = 0, .FirstArraySlice = subresource, .ArraySize = 1},
    };
    wil::com_ptr<ID3D11VideoProcessorOutputView> output;
    THROW_IF_FAILED(
        m_device->CreateVideoProcessorOutputView(target, m_enumerator.get(), &outputDescription, output.put()));

    const D3D11_BOX box = source.Visible(width, height);
    const RECT visible{static_cast<LONG>(box.left), static_cast<LONG>(box.top), static_cast<LONG>(box.right),
                       static_cast<LONG>(box.bottom)};
    const RECT whole{0, 0, width, height};
    m_context->VideoProcessorSetStreamSourceRect(m_processor.get(), 0, TRUE, &visible);
    m_context->VideoProcessorSetStreamDestRect(m_processor.get(), 0, TRUE, &whole);
    const D3D11_VIDEO_PROCESSOR_STREAM stream{.Enable = TRUE, .pInputSurface = input.get()};
    THROW_IF_FAILED(m_context->VideoProcessorBlt(m_processor.get(), output.get(), 0, 1, &stream));
}

} // namespace lc
