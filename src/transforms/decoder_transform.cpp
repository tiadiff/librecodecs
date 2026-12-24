#include "pch.h"

#include "transforms/decoder_transform.h"
#include "common/log.h"

namespace lc
{
namespace
{

// A type matches when everything it specifies about the layout of the data agrees. Other attributes,
// like the frame rate, are up to the caller.
bool Matches(IMFMediaType* offered, IMFMediaType* requested)
{
    for (const GUID& key : {MF_MT_MAJOR_TYPE, MF_MT_SUBTYPE})
    {
        GUID a{};
        GUID b{};
        if (FAILED(offered->GetGUID(key, &a)) || FAILED(requested->GetGUID(key, &b)) || a != b)
        {
            return false;
        }
    }
    UINT64 sizeA = 0;
    UINT64 sizeB = 0;
    if (SUCCEEDED(offered->GetUINT64(MF_MT_FRAME_SIZE, &sizeA)) &&
        SUCCEEDED(requested->GetUINT64(MF_MT_FRAME_SIZE, &sizeB)) && sizeA != sizeB)
    {
        return false;
    }
    for (const GUID& key : {MF_MT_AUDIO_NUM_CHANNELS, MF_MT_AUDIO_SAMPLES_PER_SECOND, MF_MT_AUDIO_BITS_PER_SAMPLE})
    {
        UINT32 a = 0;
        UINT32 b = 0;
        if (SUCCEEDED(offered->GetUINT32(key, &a)) && SUCCEEDED(requested->GetUINT32(key, &b)) && a != b)
        {
            return false;
        }
    }
    return true;
}

// True when the caller has nothing to learn from what is offered now.
bool IsUpToDate(IMFMediaType* selected, IMFMediaType* offered)
{
    BOOL same = FALSE;
    return SUCCEEDED(offered->Compare(selected, MF_ATTRIBUTES_MATCH_OUR_ITEMS, &same)) && same;
}

wil::com_ptr<IMFMediaType> Copy(IMFMediaType* type)
{
    wil::com_ptr<IMFMediaType> copy;
    THROW_IF_FAILED(MFCreateMediaType(&copy));
    THROW_IF_FAILED(type->CopyAllItems(copy.get()));
    return copy;
}

} // namespace

IMFAttributes* DecoderTransform::Attributes()
{
    if (!m_attributes)
    {
        THROW_IF_FAILED(MFCreateAttributes(&m_attributes, 8));
    }
    return m_attributes.get();
}

IMFAttributes* DecoderTransform::OutputStreamAttributes()
{
    if (!m_outputStreamAttributes)
    {
        THROW_IF_FAILED(MFCreateAttributes(&m_outputStreamAttributes, 4));
    }
    return m_outputStreamAttributes.get();
}

void DecoderTransform::SetDeviceManager(IUnknown*)
{
    THROW_HR(E_NOTIMPL);
}

bool DecoderTransform::ContinueStream(IMFMediaType*, IMFMediaType*)
{
    return false;
}

IFACEMETHODIMP DecoderTransform::GetStreamLimits(DWORD* inputMinimum, DWORD* inputMaximum, DWORD* outputMinimum,
                                                 DWORD* outputMaximum)
{
    RETURN_HR_IF(E_POINTER, !inputMinimum || !inputMaximum || !outputMinimum || !outputMaximum);
    *inputMinimum = *inputMaximum = *outputMinimum = *outputMaximum = 1;
    return S_OK;
}

IFACEMETHODIMP DecoderTransform::GetStreamCount(DWORD* inputs, DWORD* outputs)
{
    RETURN_HR_IF(E_POINTER, !inputs || !outputs);
    *inputs = *outputs = 1;
    return S_OK;
}

IFACEMETHODIMP DecoderTransform::GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*)
{
    return E_NOTIMPL; // the identifiers are the indices
}

IFACEMETHODIMP DecoderTransform::GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO* info)
{
    RETURN_HR_IF_NULL(E_POINTER, info);
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    const auto lock = m_lock.lock();
    *info = {};
    info->dwFlags = InputStreamFlags();
    return S_OK;
}

IFACEMETHODIMP DecoderTransform::GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO* info)
try
{
    RETURN_HR_IF_NULL(E_POINTER, info);
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    const auto lock = m_lock.lock();
    *info = {};
    info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    if (MajorType() == MFMediaType_Video)
    {
        info->dwFlags |= MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER | MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
    }
    info->cbSize = MaxOutputSize();
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::GetAttributes(IMFAttributes** attributes)
try
{
    RETURN_HR_IF_NULL(E_POINTER, attributes);
    const auto lock = m_lock.lock();
    wil::com_ptr<IMFAttributes>(Attributes()).copy_to(attributes);
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::GetInputStreamAttributes(DWORD, IMFAttributes**)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP DecoderTransform::GetOutputStreamAttributes(DWORD id, IMFAttributes** attributes)
try
{
    RETURN_HR_IF_NULL(E_POINTER, attributes);
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    const auto lock = m_lock.lock();
    wil::com_ptr<IMFAttributes>(OutputStreamAttributes()).copy_to(attributes);
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::DeleteInputStream(DWORD)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP DecoderTransform::AddInputStreams(DWORD, DWORD*)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP DecoderTransform::GetInputAvailableType(DWORD id, DWORD index, IMFMediaType** type)
try
{
    RETURN_HR_IF_NULL(E_POINTER, type);
    *type = nullptr;
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    const std::vector<GUID> subtypes = InputSubtypes();
    if (index >= subtypes.size())
    {
        return MF_E_NO_MORE_TYPES;
    }
    wil::com_ptr<IMFMediaType> result;
    RETURN_IF_FAILED(MFCreateMediaType(&result));
    RETURN_IF_FAILED(result->SetGUID(MF_MT_MAJOR_TYPE, MajorType()));
    RETURN_IF_FAILED(result->SetGUID(MF_MT_SUBTYPE, subtypes[index]));
    *type = result.detach();
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::GetOutputAvailableType(DWORD id, DWORD index, IMFMediaType** type)
try
{
    RETURN_HR_IF_NULL(E_POINTER, type);
    *type = nullptr;
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    const auto lock = m_lock.lock();
    if (!m_inputType)
    {
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    auto types = OutputTypes();
    if (index >= types.size())
    {
        return MF_E_NO_MORE_TYPES;
    }
    *type = types[index].detach();
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::SetInputType(DWORD id, IMFMediaType* type, DWORD flags)
try
{
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    RETURN_HR_IF(E_INVALIDARG, (flags & ~MFT_SET_TYPE_TEST_ONLY) != 0);
    const auto lock = m_lock.lock();
    const bool testOnly = (flags & MFT_SET_TYPE_TEST_ONLY) != 0;
    if (!type)
    {
        if (!testOnly)
        {
            EndStream();
            m_inputType.reset();
            m_outputType.reset();
            m_outputTypeExpired = false;
        }
        return S_OK;
    }

    GUID major{};
    GUID subtype{};
    RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, FAILED(type->GetMajorType(&major)) || major != MajorType());
    RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)));
    const std::vector<GUID> supported = InputSubtypes();
    if (std::ranges::find(supported, subtype) == supported.end())
    {
        return MF_E_INVALIDMEDIATYPE;
    }
    if (testOnly)
    {
        return S_OK;
    }

    wil::com_ptr<IMFMediaType> copy = Copy(type);
    if (m_inputType && ContinueStream(m_inputType.get(), copy.get()))
    {
        m_inputType = std::move(copy);
        return S_OK;
    }
    const wil::com_ptr<IMFMediaType> selected = std::exchange(m_outputType, nullptr);
    m_outputTypeExpired = false;
    EndStream();
    m_inputType.reset();
    BeginStream(copy.get());
    m_inputType = std::move(copy);
    if (selected)
    {
        // The player of Windows changes the input type in the middle of a stream and goes on. The output type
        // stays if it can; otherwise the caller hears from ProcessOutput() that it has to select one.
        const auto types = OutputTypes();
        const auto match =
            std::ranges::find_if(types, [&](const auto& type) { return IsUpToDate(selected.get(), type.get()); });
        m_outputTypeExpired = match == types.end();
        if (!m_outputTypeExpired)
        {
            SelectOutputType(static_cast<size_t>(match - types.begin()), selected.get());
            m_outputType = selected;
        }
    }
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::SetOutputType(DWORD id, IMFMediaType* type, DWORD flags)
try
{
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    RETURN_HR_IF(E_INVALIDARG, (flags & ~MFT_SET_TYPE_TEST_ONLY) != 0);
    const auto lock = m_lock.lock();
    const bool testOnly = (flags & MFT_SET_TYPE_TEST_ONLY) != 0;
    if (!type)
    {
        if (!testOnly)
        {
            m_outputType.reset();
            m_outputTypeExpired = false;
        }
        return S_OK;
    }
    if (!m_inputType)
    {
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }

    const auto types = OutputTypes();
    const auto match = std::ranges::find_if(types, [&](const auto& offered) { return Matches(offered.get(), type); });
    if (match == types.end())
    {
        return MF_E_INVALIDMEDIATYPE;
    }
    if (!testOnly)
    {
        wil::com_ptr<IMFMediaType> copy = Copy(type);
        SelectOutputType(static_cast<size_t>(match - types.begin()), copy.get());
        m_outputType = std::move(copy);
        m_outputTypeExpired = false;
    }
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::GetInputCurrentType(DWORD id, IMFMediaType** type)
try
{
    RETURN_HR_IF_NULL(E_POINTER, type);
    *type = nullptr;
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    const auto lock = m_lock.lock();
    if (!m_inputType)
    {
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    *type = Copy(m_inputType.get()).detach();
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::GetOutputCurrentType(DWORD id, IMFMediaType** type)
try
{
    RETURN_HR_IF_NULL(E_POINTER, type);
    *type = nullptr;
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    const auto lock = m_lock.lock();
    if (!m_outputType)
    {
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    *type = Copy(m_outputType.get()).detach();
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::GetInputStatus(DWORD id, DWORD* flags)
try
{
    RETURN_HR_IF_NULL(E_POINTER, flags);
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    const auto lock = m_lock.lock();
    if (!m_inputType)
    {
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    *flags = HasOutput() ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::GetOutputStatus(DWORD* flags)
try
{
    RETURN_HR_IF_NULL(E_POINTER, flags);
    const auto lock = m_lock.lock();
    if (!m_inputType)
    {
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    *flags = HasOutput() ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::SetOutputBounds(LONGLONG, LONGLONG)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP DecoderTransform::ProcessEvent(DWORD, IMFMediaEvent*)
{
    return E_NOTIMPL;
}

IFACEMETHODIMP DecoderTransform::ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR parameter)
try
{
    const auto lock = m_lock.lock();
    switch (message)
    {
    case MFT_MESSAGE_COMMAND_FLUSH:
        if (m_inputType)
        {
            Flush();
        }
        return S_OK;
    case MFT_MESSAGE_COMMAND_DRAIN:
        if (m_inputType)
        {
            Drain();
        }
        return S_OK;
    case MFT_MESSAGE_SET_D3D_MANAGER:
        SetDeviceManager(reinterpret_cast<IUnknown*>(parameter));
        return S_OK;
    case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
    case MFT_MESSAGE_NOTIFY_END_STREAMING:
    case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
    case MFT_MESSAGE_NOTIFY_END_OF_STREAM:
    case MFT_MESSAGE_NOTIFY_RELEASE_RESOURCES:
    case MFT_MESSAGE_NOTIFY_REACQUIRE_RESOURCES:
        return S_OK;
    default:
        return E_NOTIMPL;
    }
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::ProcessInput(DWORD id, IMFSample* sample, DWORD flags)
try
{
    RETURN_HR_IF_NULL(E_POINTER, sample);
    RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, id != 0);
    RETURN_HR_IF(E_INVALIDARG, flags != 0);
    const auto lock = m_lock.lock();
    if (!m_inputType)
    {
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    if (HasOutput())
    {
        return MF_E_NOTACCEPTING;
    }
    Decode(sample);
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP DecoderTransform::ProcessOutput(DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER* buffers, DWORD* status)
try
{
    RETURN_HR_IF(E_POINTER, !buffers || !status);
    RETURN_HR_IF(E_INVALIDARG, count != 1 || (flags & ~MFT_PROCESS_OUTPUT_DISCARD_WHEN_NO_BUFFER) != 0);
    const auto lock = m_lock.lock();
    *status = 0;
    buffers[0].dwStatus = 0;
    buffers[0].pEvents = nullptr;
    if (!m_inputType || (!m_outputType && !m_outputTypeExpired))
    {
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    if (m_outputTypeExpired || FormatChanged())
    {
        // The caller asks for the new types and selects one before it goes on.
        m_outputTypeExpired = false;
        m_outputType.reset();
        buffers[0].dwStatus = MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE;
        return MF_E_TRANSFORM_STREAM_CHANGE;
    }
    RETURN_HR_IF_MSG(E_INVALIDARG, buffers[0].pSample != nullptr, "the decoder provides the samples");
    wil::com_ptr<IMFSample> sample = NextSample();
    if (!sample)
    {
        return MF_E_TRANSFORM_NEED_MORE_INPUT;
    }
    buffers[0].pSample = sample.detach();
    return S_OK;
}
CATCH_RETURN();

} // namespace lc
