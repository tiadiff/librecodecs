#pragma once

// Delivers decoded pictures as Media Foundation samples, in system memory or as Direct3D 11 textures.

#include "transforms/texture_converter.h"

namespace lc
{

// An uncompressed format as Media Foundation, FFmpeg and DXGI know it.
struct OutputFormat
{
    GUID subtype;
    AVPixelFormat pixelFormat;
    DXGI_FORMAT dxgiFormat; // DXGI_FORMAT_UNKNOWN: only possible in system memory
};

// The formats a device can hold as textures. Old ones and those of virtual machines do not know all of them.
std::vector<DXGI_FORMAT> TextureFormatsOf(ID3D11Device* device);

// The formats a decoded picture can be delivered in, the best one first: as textures, which are limited to the
// given formats, or in system memory if there are none. The CPU can convert a picture to all of them; one that
// was decoded on the GPU stays there.
std::vector<OutputFormat> OutputFormatsFor(AVPixelFormat decoded, std::span<const DXGI_FORMAT> textureFormats);

class FrameWriter
{
public:
    // Selects textures on the device of the manager, or system memory when it is null.
    void SetDevice(IMFDXGIDeviceManager* manager, ID3D11Device* device);

    // Selects what Write() produces. The size is that of the visible picture; the samples are rounded up
    // to even dimensions. The attributes are the wishes of the component that receives the samples.
    void SetFormat(const OutputFormat& format, int width, int height, IMFAttributes* attributes);

    // Converts pictures with this matrix to the one of BT.709, for a component that assumes it whatever the type says.
    // Not possible for what stays on the GPU. Unspecified, which is the default: the matrix stays.
    void ConvertMatrixFrom(AVColorSpace matrix) noexcept { m_matrix = matrix; }

    wil::com_ptr<IMFSample> Write(const AVFrame& frame);

private:
    struct TextureTarget
    {
        wil::com_ptr<ID3D11Texture2D> texture;
        UINT subresource = 0;
    };

    wil::com_ptr<IMFSample> AllocateSample();
    void WriteToMemory(const AVFrame& frame, IMFSample* sample);
    void WriteTexture(const AVFrame& frame, const TextureTarget& target);
    bool ConvertTexture(const DecodedTexture& source, const TextureTarget& target);
    void Upload(const AVFrame& frame, const TextureTarget& target);
    void ConvertPicture(const AVFrame& original, uint8_t* const planes[], const int strides[]);
    void CreateStagingTextures();

    OutputFormat m_format{};
    int m_width = 0;
    int m_height = 0;
    AVColorSpace m_matrix = AVCOL_SPC_UNSPECIFIED;

    wil::com_ptr<IMFDXGIDeviceManager> m_manager;
    wil::com_ptr<ID3D11Device> m_device;
    wil::com_ptr<ID3D11DeviceContext> m_context;
    wil::com_ptr<IMFVideoSampleAllocatorEx> m_allocator;

    // Several textures, so that filling one does not have to wait for the GPU to finish with the last.
    std::array<wil::com_ptr<ID3D11Texture2D>, 3> m_staging;
    size_t m_nextStaging = 0;

    std::unique_ptr<TextureConverter> m_converter;
    bool m_converterFailed = false;
    TextureReader m_reader; // for what the video processor cannot do

    ScalerPtr m_scaler;
};

} // namespace lc
