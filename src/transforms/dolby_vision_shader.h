#pragma once

// What DolbyVisionConverter does on the GPU.

#include "codecs/dolby_vision.h"

namespace lc
{

class DolbyVisionShader
{
public:
    // Throws when the device is not made for it.
    explicit DolbyVisionShader(ID3D11Device* device);

    // The visible part of a picture in HDR10. The texture has the format P010 and stays as it is until the next call.
    ID3D11Texture2D* Convert(const AVFrame& frame, const DolbyVision& instructions);

private:
    // A texture and its views, for one or two planes.
    struct Surface
    {
        wil::com_ptr<ID3D11Texture2D> texture;
        std::array<wil::com_ptr<ID3D11ShaderResourceView>, 2> sources;
        std::array<wil::com_ptr<ID3D11RenderTargetView>, 2> targets;
    };
    Surface CreateSurface(DXGI_FORMAT format, UINT width, UINT height, UINT bindFlags) const;
    void Draw(ID3D11PixelShader* shader, ID3D11RenderTargetView* target,
              const std::array<ID3D11ShaderResourceView*, 2>& sources, UINT width, UINT height);

    wil::com_ptr<ID3D11Device> m_device;
    wil::com_ptr<ID3D11DeviceContext> m_immediate;
    // Records the commands, which are then executed at once. The device belongs to the renderer, which goes on drawing
    // with it and must not find anything changed.
    wil::com_ptr<ID3D11DeviceContext> m_recorder;

    wil::com_ptr<ID3D11VertexShader> m_corner;
    wil::com_ptr<ID3D11PixelShader> m_reshapeChroma;
    wil::com_ptr<ID3D11PixelShader> m_convertLuma;
    wil::com_ptr<ID3D11PixelShader> m_convertChroma;
    wil::com_ptr<ID3D11SamplerState> m_sampler;
    wil::com_ptr<ID3D11Buffer> m_constants;

    UINT m_width = 0;
    UINT m_height = 0;
    Surface m_source; // the textures of the decoder are not made for shaders
    Surface m_reshaped;
    Surface m_result;
};

} // namespace lc
