#pragma once

// The part of IMFTransform that is the same for all decoders: one input, one output, synchronous.
//
// A decoder works as soon as it gets a sample and queues what comes out. That keeps the contract simple:
// input is accepted exactly when no output is waiting, so a caller is never told both to wait and to go on.

namespace lc
{

using TransformFlags = Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>;

class DecoderTransform : public Microsoft::WRL::Implements<TransformFlags, IMFTransform, Microsoft::WRL::FtmBase>
{
public:
    // IMFTransform
    IFACEMETHODIMP GetStreamLimits(DWORD* inputMinimum, DWORD* inputMaximum, DWORD* outputMinimum,
                                   DWORD* outputMaximum) override;
    IFACEMETHODIMP GetStreamCount(DWORD* inputs, DWORD* outputs) override;
    IFACEMETHODIMP GetStreamIDs(DWORD inputCount, DWORD* inputIds, DWORD outputCount, DWORD* outputIds) override;
    IFACEMETHODIMP GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO* info) override;
    IFACEMETHODIMP GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO* info) override;
    IFACEMETHODIMP GetAttributes(IMFAttributes** attributes) override;
    IFACEMETHODIMP GetInputStreamAttributes(DWORD id, IMFAttributes** attributes) override;
    IFACEMETHODIMP GetOutputStreamAttributes(DWORD id, IMFAttributes** attributes) override;
    IFACEMETHODIMP DeleteInputStream(DWORD id) override;
    IFACEMETHODIMP AddInputStreams(DWORD count, DWORD* ids) override;
    IFACEMETHODIMP GetInputAvailableType(DWORD id, DWORD index, IMFMediaType** type) override;
    IFACEMETHODIMP GetOutputAvailableType(DWORD id, DWORD index, IMFMediaType** type) override;
    IFACEMETHODIMP SetInputType(DWORD id, IMFMediaType* type, DWORD flags) override;
    IFACEMETHODIMP SetOutputType(DWORD id, IMFMediaType* type, DWORD flags) override;
    IFACEMETHODIMP GetInputCurrentType(DWORD id, IMFMediaType** type) override;
    IFACEMETHODIMP GetOutputCurrentType(DWORD id, IMFMediaType** type) override;
    IFACEMETHODIMP GetInputStatus(DWORD id, DWORD* flags) override;
    IFACEMETHODIMP GetOutputStatus(DWORD* flags) override;
    IFACEMETHODIMP SetOutputBounds(LONGLONG lower, LONGLONG upper) override;
    IFACEMETHODIMP ProcessEvent(DWORD id, IMFMediaEvent* event) override;
    IFACEMETHODIMP ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR parameter) override;
    IFACEMETHODIMP ProcessInput(DWORD id, IMFSample* sample, DWORD flags) override;
    IFACEMETHODIMP ProcessOutput(DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER* buffers, DWORD* status) override;

protected:
    // All of these are called with the lock held and may throw.

    // Prepares for a new stream. Throws MF_E_INVALIDMEDIATYPE when it cannot be decoded.
    virtual void BeginStream(IMFMediaType* type) = 0;
    // Goes on with the same stream after its type has changed. False when it has to begin anew.
    virtual bool ContinueStream(IMFMediaType* before, IMFMediaType* now);
    virtual void EndStream() = 0;

    // The types the current stream can be delivered in, the best one first.
    virtual std::vector<wil::com_ptr<IMFMediaType>> OutputTypes() = 0;
    virtual void SelectOutputType(size_t index, IMFMediaType* type) = 0;

    virtual void Decode(IMFSample* sample) = 0;
    virtual void Drain() = 0;
    virtual void Flush() = 0;

    // True when a sample is waiting, or a change of the output format.
    virtual bool HasOutput() = 0;
    // True when the next sample does not fit the output type any more. From then on OutputTypes() describes
    // the new format.
    virtual bool FormatChanged() = 0;
    // The next sample, or null when more input is needed.
    virtual wil::com_ptr<IMFSample> NextSample() = 0;

    virtual DWORD InputStreamFlags() const noexcept = 0;
    virtual DWORD MaxOutputSize() = 0;
    virtual GUID MajorType() const noexcept = 0;
    virtual std::vector<GUID> InputSubtypes() const = 0;
    virtual void SetDeviceManager(IUnknown* manager);

    IMFAttributes* Attributes();
    IMFAttributes* OutputStreamAttributes();
    IMFMediaType* OutputType() const noexcept { return m_outputType.get(); }

    wil::critical_section m_lock;

private:
    wil::com_ptr<IMFMediaType> m_inputType;
    wil::com_ptr<IMFMediaType> m_outputType;
    bool m_outputTypeExpired = false; // the caller does not know yet that a new input type has made it invalid
    wil::com_ptr<IMFAttributes> m_attributes;
    wil::com_ptr<IMFAttributes> m_outputStreamAttributes;
};

} // namespace lc
