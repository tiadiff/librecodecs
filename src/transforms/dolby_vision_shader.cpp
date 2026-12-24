#include "pch.h"

#include "transforms/dolby_vision_shader.h"

#include "shaders/ConvertChroma.h"
#include "shaders/ConvertLuma.h"
#include "shaders/Corner.h"
#include "shaders/ReshapeChroma.h"

namespace lc
{
namespace
{

using Vector4 = std::array<float, 4>;

// The constants in dolby_vision.hlsl.
struct Constants
{
    struct Piece
    {
        std::array<Vector4, 6> factors{};
    };
    std::array<Piece, 3 * kMaxDolbyVisionPieces> pieces{};
    std::array<std::array<float, kMaxDolbyVisionPieces>, 3> begins{};
    Vector4 lowest{};
    Vector4 highest{};
    Vector4 isMixed{};
    std::array<Vector4, 3> toCones{};
    std::array<Vector4, 3> toRgb{};
    std::array<float, 2> lumaTexel{};
    std::array<float, 2> chromaTexel{};
    std::array<float, 2> siting{};
    std::array<float, 2> unused{};
};
static_assert(sizeof(Constants) % 16 == 0);

Constants::Piece ToConstants(const DolbyVision::Piece& piece) noexcept
{
    Constants::Piece result;
    for (size_t power = 0; power < piece.factors.size(); ++power)
    {
        const auto& factors = piece.factors[power];
        std::ranges::copy_n(factors.begin(), 3, result.factors[2 * power].begin());
        std::ranges::copy_n(factors.begin() + 3, 4, result.factors[2 * power + 1].begin());
    }
    result.factors[0][3] = piece.constant;
    return result;
}

Constants ToConstants(const DolbyVision& instructions, UINT width, UINT height, const ChromaSiting& siting) noexcept
{
    constexpr float kNever = 2; // no value is as large as that
    Constants result;
    for (size_t i = 0; i < 3; ++i)
    {
        const DolbyVision::Curve& curve = instructions.curves[i];
        result.begins[i].fill(kNever);
        for (size_t piece = 0; piece < curve.pieces.size(); ++piece)
        {
            result.pieces[i * kMaxDolbyVisionPieces + piece] = ToConstants(curve.pieces[piece]);
            if (piece > 0)
            {
                result.begins[i][piece - 1] = curve.pieces[piece].begin;
            }
        }
        result.lowest[i] = curve.lowest;
        result.highest[i] = curve.highest;
        result.isMixed[i] = curve.isMixed ? 1.0f : 0.0f;
        std::ranges::copy(instructions.toCones[i], result.toCones[i].begin());
        result.toCones[i][3] = instructions.offset[i];
        std::ranges::copy(instructions.toRgb[i], result.toRgb[i].begin());
    }
    result.lumaTexel = {1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height)};
    result.chromaTexel = {2.0f / static_cast<float>(width), 2.0f / static_cast<float>(height)};
    result.siting = {siting.x, siting.y};
    return result;
}

} // namespace

DolbyVisionShader::DolbyVisionShader(ID3D11Device* device) : m_device(device)
{
    device->GetImmediateContext(&m_immediate);
    THROW_IF_FAILED(device->CreateDeferredContext(0, &m_recorder));

    THROW_IF_FAILED(device->CreateVertexShader(kCorner, sizeof(kCorner), nullptr, &m_corner));
    THROW_IF_FAILED(device->CreatePixelShader(kReshapeChroma, sizeof(kReshapeChroma), nullptr, &m_reshapeChroma));
    THROW_IF_FAILED(device->CreatePixelShader(kConvertLuma, sizeof(kConvertLuma), nullptr, &m_convertLuma));
    THROW_IF_FAILED(device->CreatePixelShader(kConvertChroma, sizeof(kConvertChroma), nullptr, &m_convertChroma));

    const D3D11_SAMPLER_DESC sampler{
        .Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR,
        .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
        .MaxAnisotropy = 1,
        .ComparisonFunc = D3D11_COMPARISON_NEVER,
        .MaxLOD = D3D11_FLOAT32_MAX,
    };
    THROW_IF_FAILED(device->CreateSamplerState(&sampler, &m_sampler));
    const D3D11_BUFFER_DESC constants{
        .ByteWidth = sizeof(Constants),
        .Usage = D3D11_USAGE_DEFAULT,
        .BindFlags = D3D11_BIND_CONSTANT_BUFFER,
    };
    THROW_IF_FAILED(device->CreateBuffer(&constants, nullptr, &m_constants));
}

DolbyVisionShader::Surface DolbyVisionShader::CreateSurface(DXGI_FORMAT format, UINT width, UINT height,
                                                            UINT bindFlags) const
{
    const D3D11_TEXTURE2D_DESC description{
        .Width = width,
        .Height = height,
        .MipLevels = 1,
        .ArraySize = 1,
        .Format = format,
        .SampleDesc = {1, 0},
        .Usage = D3D11_USAGE_DEFAULT,
        .BindFlags = bindFlags,
    };
    Surface surface;
    THROW_IF_FAILED(m_device->CreateTexture2D(&description, nullptr, surface.texture.put()));

    // The format of a view tells which plane it is for.
    const std::array planes = format == DXGI_FORMAT_P010 ? std::array{DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_R16G16_UNORM}
                                                         : std::array{format, DXGI_FORMAT_UNKNOWN};
    for (size_t i = 0; i < planes.size() && planes[i] != DXGI_FORMAT_UNKNOWN; ++i)
    {
        if (bindFlags & D3D11_BIND_SHADER_RESOURCE)
        {
            const CD3D11_SHADER_RESOURCE_VIEW_DESC view(D3D11_SRV_DIMENSION_TEXTURE2D, planes[i], 0, 1);
            THROW_IF_FAILED(m_device->CreateShaderResourceView(surface.texture.get(), &view, surface.sources[i].put()));
        }
        if (bindFlags & D3D11_BIND_RENDER_TARGET)
        {
            const CD3D11_RENDER_TARGET_VIEW_DESC view(D3D11_RTV_DIMENSION_TEXTURE2D, planes[i]);
            THROW_IF_FAILED(m_device->CreateRenderTargetView(surface.texture.get(), &view, surface.targets[i].put()));
        }
    }
    return surface;
}

void DolbyVisionShader::Draw(ID3D11PixelShader* shader, ID3D11RenderTargetView* target,
                             const std::array<ID3D11ShaderResourceView*, 2>& sources, UINT width, UINT height)
{
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    m_recorder->RSSetViewports(1, &viewport);
    m_recorder->OMSetRenderTargets(1, &target, nullptr); // first: a texture cannot be written and read at once
    m_recorder->PSSetShaderResources(0, static_cast<UINT>(sources.size()), sources.data());
    m_recorder->PSSetShader(shader, nullptr, 0);
    m_recorder->Draw(3, 0);
}

ID3D11Texture2D* DolbyVisionShader::Convert(const AVFrame& frame, const DolbyVision& instructions)
{
    const UINT width = (static_cast<UINT>(frame.width) + 1) & ~1u;
    const UINT height = (static_cast<UINT>(frame.height) + 1) & ~1u;
    if (width != m_width || height != m_height)
    {
        constexpr UINT kBoth = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        m_source = CreateSurface(DXGI_FORMAT_P010, width, height, D3D11_BIND_SHADER_RESOURCE);
        m_reshaped = CreateSurface(DXGI_FORMAT_R16G16_UNORM, width / 2, height / 2, kBoth);
        m_result = CreateSurface(DXGI_FORMAT_P010, width, height, kBoth);
        m_width = width;
        m_height = height;
    }

    const UINT left = static_cast<UINT>(frame.crop_left) & ~1u;
    const UINT top = static_cast<UINT>(frame.crop_top) & ~1u;
    const D3D11_BOX visible{left, top, 0, left + width, top + height, 1};
    auto* decoded = reinterpret_cast<ID3D11Texture2D*>(frame.data[0]);
    const auto slice = static_cast<UINT>(reinterpret_cast<intptr_t>(frame.data[1]));
    m_recorder->CopySubresourceRegion(m_source.texture.get(), 0, 0, 0, 0, decoded, slice, &visible);

    const Constants constants = ToConstants(instructions, width, height, SitingOf(frame));
    m_recorder->UpdateSubresource(m_constants.get(), 0, nullptr, &constants, 0, 0);
    m_recorder->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_recorder->VSSetShader(m_corner.get(), nullptr, 0);
    m_recorder->PSSetConstantBuffers(0, 1, m_constants.addressof());
    m_recorder->PSSetSamplers(0, 1, m_sampler.addressof());

    ID3D11ShaderResourceView* const luma = m_source.sources[0].get();
    ID3D11ShaderResourceView* const reshaped = m_reshaped.sources[0].get();
    Draw(m_reshapeChroma.get(), m_reshaped.targets[0].get(), {luma, m_source.sources[1].get()}, width / 2, height / 2);
    Draw(m_convertLuma.get(), m_result.targets[0].get(), {luma, reshaped}, width, height);
    Draw(m_convertChroma.get(), m_result.targets[1].get(), {luma, reshaped}, width / 2, height / 2);

    wil::com_ptr<ID3D11CommandList> commands;
    THROW_IF_FAILED(m_recorder->FinishCommandList(FALSE, &commands));
    m_immediate->ExecuteCommandList(commands.get(), TRUE);
    return m_result.texture.get();
}

} // namespace lc
