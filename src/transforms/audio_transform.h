#pragma once

// The audio decoder as a Media Foundation transform.

#include "codecs/audio_decoder.h"
#include "transforms/decoder_transform.h"

namespace lc
{

class AudioTransform final : public Microsoft::WRL::RuntimeClass<TransformFlags, DecoderTransform>
{
InspectableClass(L"LibreCodecs.AudioDecoder", BaseTrust)

    public : AudioTransform();

protected:
    void BeginStream(IMFMediaType* type) override;
    void EndStream() override;
    std::vector<wil::com_ptr<IMFMediaType>> OutputTypes() override;
    void SelectOutputType(size_t index, IMFMediaType* type) override;
    void Decode(IMFSample* sample) override;
    void Drain() override;
    void Flush() override;
    bool HasOutput() override;
    bool FormatChanged() override;
    wil::com_ptr<IMFSample> NextSample() override;
    DWORD InputStreamFlags() const noexcept override;
    DWORD MaxOutputSize() override;
    GUID MajorType() const noexcept override { return MFMediaType_Audio; }
    std::vector<GUID> InputSubtypes() const override;

private:
    std::vector<PcmFormat> AvailableFormats() const;
    void Advance();

    std::unique_ptr<AudioDecoder> m_decoder;
    std::optional<AudioDecoder::Block> m_block; // the next output
    bool m_formatChanged = false;
};

} // namespace lc
