#pragma once

// Turns the pictures of Dolby Vision profile 5 into HDR10, wherever they are: on the GPU or in system memory.

#include "codecs/decoded_texture.h"
#include "codecs/dolby_vision.h"

namespace lc
{

class DolbyVisionShader;

class DolbyVisionConverter
{
public:
    DolbyVisionConverter();
    ~DolbyVisionConverter();

    void SetDevice(ID3D11Device* device);

    // Forgets the instructions, for a new stream.
    void Reset() noexcept { m_instructions.reset(); }

    // Reads what comes with a picture. Without any instructions, those of the last one are still valid.
    void Read(const AVFrame& frame);

    // The instructions for the last picture that was read. Null when it has ordinary colours.
    const DolbyVision* Instructions() const noexcept { return m_instructions ? &*m_instructions : nullptr; }

    // Follows the instructions. The result stays valid until the next call.
    const AVFrame& Convert(const AVFrame& frame);

private:
    void ConvertInMemory(const AVFrame& frame);

    std::optional<DolbyVision> m_instructions;
    wil::com_ptr<ID3D11Device> m_device;
    std::unique_ptr<DolbyVisionShader> m_shader;
    TextureReader m_reader;
    FramePtr m_result;
    std::vector<float> m_buffer;
};

} // namespace lc
