#include "pch.h"

#include "properties/property_handler.h"
#include "common/guids.h"
#include "properties/file_properties.h"

namespace lc
{
namespace
{

// Leaves nothing in the other process, so that it can end.
wil::com_ptr<IPropertyStore> Copy(IPropertyStore* source)
{
    wil::com_ptr<IPropertyStore> copy;
    THROW_IF_FAILED(PSCreateMemoryPropertyStore(IID_PPV_ARGS(&copy)));
    DWORD count = 0;
    THROW_IF_FAILED(source->GetCount(&count));
    for (DWORD i = 0; i < count; ++i)
    {
        PROPERTYKEY key{};
        THROW_IF_FAILED(source->GetAt(i, &key));
        wil::unique_prop_variant value;
        THROW_IF_FAILED(source->GetValue(key, &value));
        THROW_IF_FAILED(copy->SetValue(key, value));
    }
    return copy;
}

wil::com_ptr<IPropertyStore> ReadInOtherProcess(IStream* stream)
{
    wil::com_ptr<IInitializeWithStream> reader;
    if (FAILED_LOG(CoCreateInstance(CLSID_PropertyReader, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&reader))))
    {
        // Processes that may not start others are there for such work, like the one of the search.
        return ReadFileProperties(stream);
    }
    THROW_IF_FAILED(reader->Initialize(stream, STGM_READ));
    return Copy(reader.query<IPropertyStore>().get());
}

} // namespace

IFACEMETHODIMP PropertyHandler::Initialize(IStream* stream, DWORD mode)
try
{
    RETURN_HR_IF_NULL(E_POINTER, stream);
    if ((mode & (STGM_WRITE | STGM_READWRITE)) != 0)
    {
        return STG_E_ACCESSDENIED; // Explorer tries this first
    }
    const auto lock = m_lock.lock();
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED), m_properties != nullptr);
    m_properties = m_role == Role::Reader ? ReadFileProperties(stream) : ReadInOtherProcess(stream);
    return S_OK;
}
CATCH_RETURN();

IFACEMETHODIMP PropertyHandler::GetCount(DWORD* count)
{
    const auto lock = m_lock.lock();
    return m_properties ? m_properties->GetCount(count) : E_UNEXPECTED;
}

IFACEMETHODIMP PropertyHandler::GetAt(DWORD index, PROPERTYKEY* key)
{
    const auto lock = m_lock.lock();
    return m_properties ? m_properties->GetAt(index, key) : E_UNEXPECTED;
}

IFACEMETHODIMP PropertyHandler::GetValue(REFPROPERTYKEY key, PROPVARIANT* property)
{
    const auto lock = m_lock.lock();
    return m_properties ? m_properties->GetValue(key, property) : E_UNEXPECTED;
}

IFACEMETHODIMP PropertyHandler::SetValue(REFPROPERTYKEY, REFPROPVARIANT)
{
    return STG_E_ACCESSDENIED;
}

IFACEMETHODIMP PropertyHandler::Commit()
{
    return STG_E_ACCESSDENIED;
}

IFACEMETHODIMP PropertyHandler::IsPropertyWritable(REFPROPERTYKEY)
{
    return S_FALSE;
}

} // namespace lc
