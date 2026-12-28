#pragma once

// The video decoder as a Media Foundation transform.

#include "codecs/video_decoder.h"
#include "transforms/decoder_transform.h"
#include "transforms/dolby_vision_converter.h"
#include "transforms/frame_writer.h"
#include "transforms/lateness.h"

namespace lc
{

class VideoTransform final
    : public Microsoft::WRL::RuntimeClass<TransformFlags, DecoderTransform, ICodecAPI,
                                          Microsoft::WRL::ChainInterfaces<IMFQualityAdvise2, IMFQualityAdvise>,
                                          IMFQualityAdviseLimits>
{
public:
    VideoTransform();

    // IMFQualityAdvise2: the player tells how late each picture is, and the decoder does something about it. It leaves
    // out some of the pictures that no other refers to, or all of them. Without others, those that follow would be
    // wrong.
    IFACEMETHODIMP NotifyQualityEvent(IMFMediaEvent* event, DWORD* flags) override;

    // IMFQualityAdvise: the same for players that decide themselves
    IFACEMETHODIMP SetDropMode(MF_QUALITY_DROP_MODE mode) override;
    IFACEMETHODIMP SetQualityLevel(MF_QUALITY_LEVEL level) override;
    IFACEMETHODIMP GetDropMode(MF_QUALITY_DROP_MODE* mode) override;
    IFACEMETHODIMP GetQualityLevel(MF_QUALITY_LEVEL* level) override;
    IFACEMETHODIMP DropTime(LONGLONG time) override;

    // IMFQualityAdviseLimits
    IFACEMETHODIMP GetMaximumDropMode(MF_QUALITY_DROP_MODE* mode) override;
    IFACEMETHODIMP GetMinimumQualityLevel(MF_QUALITY_LEVEL* level) override;

    // ICodecAPI: the settings are the attributes of the transform with the same names.
    IFACEMETHODIMP IsSupported(const GUID* api) override;
    IFACEMETHODIMP IsModifiable(const GUID* api) override;
    IFACEMETHODIMP GetParameterRange(const GUID* api, VARIANT* minimum, VARIANT* maximum, VARIANT* step) override;
    IFACEMETHODIMP GetParameterValues(const GUID* api, VARIANT** values, ULONG* count) override;
    IFACEMETHODIMP GetDefaultValue(const GUID* api, VARIANT* variant) override;
    IFACEMETHODIMP GetValue(const GUID* api, VARIANT* variant) override;
    IFACEMETHODIMP SetValue(const GUID* api, VARIANT* variant) override;
    IFACEMETHODIMP RegisterForEvent(const GUID* api, LONG_PTR userData) override;
    IFACEMETHODIMP UnregisterForEvent(const GUID* api) override;
    IFACEMETHODIMP SetAllDefaults() override;
    IFACEMETHODIMP SetValueWithNotify(const GUID* api, VARIANT* value, GUID** changed, ULONG* count) override;
    IFACEMETHODIMP SetAllDefaultsWithNotify(GUID** changed, ULONG* count) override;
    IFACEMETHODIMP GetAllSettings(IStream* stream) override;
    IFACEMETHODIMP SetAllSettings(IStream* stream) override;
    IFACEMETHODIMP SetAllSettingsWithNotify(IStream* stream, GUID** changed, ULONG* count) override;

protected:
    void BeginStream(IMFMediaType* type) override;
    bool ContinueStream(IMFMediaType* before, IMFMediaType* now) override;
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
    GUID MajorType() const noexcept override { return MFMediaType_Video; }
    std::vector<GUID> InputSubtypes() const override;
    void SetDeviceManager(IUnknown* manager) override;

private:
    // Everything about the pictures that the output type tells.
    struct PictureFormat
    {
        int width = 0;
        int height = 0;
        AVPixelFormat pixelFormat = AV_PIX_FMT_NONE;
        AVRational pixelAspect{1, 1};
        AVRational frameRate{0, 1};
        ColorDescription color;
        HdrMetadata hdr;
        bool isSeen = false;          // in a picture, and not only read in the headers
        bool hasUnknownDepth = false; // nobody has said yet how many bits the colours have
    };

    PictureFormat Describe(const AVFrame& frame) const;
    bool NeedsNewType(const PictureFormat& actual) const;
    wil::com_ptr<IMFMediaType> CreateOutputType(const OutputFormat& format) const;
    std::vector<OutputFormat> FormatsFor(const PictureFormat& pictures) const;
    std::vector<OutputFormat> AvailableFormats() const;
    void OpenDevice();
    void CloseDevice() noexcept;
    void FollowDeviceChange();
    void ConfigureWriter();

    StreamFormat m_stream;
    std::unique_ptr<VideoDecoder> m_decoder;
    DolbyVisionConverter m_dolbyVision;
    FrameWriter m_writer;
    PictureFormat m_announced;              // what OutputTypes() describes
    std::optional<OutputFormat> m_selected; // what the caller chose
    int64_t m_nextTime = 0;                 // for frames without a timestamp
    bool m_discontinuity = false;

    Lateness m_lateness;
    std::atomic<MF_QUALITY_DROP_MODE> m_dropMode = MF_DROP_MODE_NONE; // what the player wants

    wil::com_ptr<IMFDXGIDeviceManager> m_manager;
    HANDLE m_deviceHandle = nullptr;
    wil::com_ptr<ID3D11Device> m_device;
    std::vector<DXGI_FORMAT> m_textureFormats; // of m_device
};

} // namespace lc
