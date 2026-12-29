#pragma once

// Pictures that a graphics card has decoded, and how they get to system memory.

#include "common/ffmpeg.h"

namespace lc
{

// The texture of a decoded picture, which usually is one of many in an array.
struct DecodedTexture
{
    explicit DecodedTexture(const AVFrame& frame);

    // The visible part. It is larger than the picture where a dimension of that is odd.
    D3D11_BOX Visible(int width, int height) const noexcept;

    ID3D11Texture2D* texture = nullptr;
    UINT slice = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    wil::com_ptr<ID3D11Device> device;
    UINT left = 0; // where the visible part begins; even, so that the colours stay where they belong
    UINT top = 0;
};

// Unpacks a mapped 12-bit 4:2:0 surface to the CPU decoder's layout, preserving all twelve bits.
FramePtr PlanarMain12(const AVFrame& picture);

// Brings pictures to system memory. The graphics card does that, and the CPU can go on with something else meanwhile.
class TextureReader
{
public:
    // Begins with the visible part of a picture. The result has no data yet.
    FramePtr Begin(const AVFrame& frame);
    static bool IsOnItsWay(const AVFrame& picture) noexcept { return !picture.data[0]; }

    // Waits for the data.
    static void Finish(AVFrame& picture);

    // Both at once.
    FramePtr Read(const AVFrame& frame);

private:
    struct Staging;

    std::shared_ptr<Staging> FindStaging(ID3D11Device* device, DXGI_FORMAT format, UINT width, UINT height);

    wil::com_ptr<ID3D11Device> m_device;
    D3D11_TEXTURE2D_DESC m_description{};
    std::vector<std::shared_ptr<Staging>> m_stagings; // free if nobody else has them
};

} // namespace lc
