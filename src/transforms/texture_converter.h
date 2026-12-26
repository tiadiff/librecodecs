#pragma once

// Changes the layout of pictures that a graphics card has decoded, with the video processor of the same card.

#include "codecs/decoded_texture.h"

namespace lc
{

class TextureConverter
{
public:
    explicit TextureConverter(ID3D11Device* device);

    // Whether the card can do it. This does not depend on the size.
    bool Supports(DXGI_FORMAT from, DXGI_FORMAT to);

    // Fills the target, which has the given size, with the visible part of a picture.
    void Convert(const DecodedTexture& source, ID3D11Texture2D* target, UINT subresource, int width, int height);

private:
    void Prepare(int sourceWidth, int sourceHeight, int width, int height);

    wil::com_ptr<ID3D11VideoDevice> m_device;
    wil::com_ptr<ID3D11VideoContext> m_context;
    wil::com_ptr<ID3D11VideoProcessorEnumerator> m_enumerator;
    wil::com_ptr<ID3D11VideoProcessor> m_processor;
    std::array<int, 4> m_sizes{}; // for which there is a processor
};

} // namespace lc
