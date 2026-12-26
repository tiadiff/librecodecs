#pragma once

// Gives Explorer, the search and players the properties of the files that Windows cannot read itself.

#include <propsys.h>

namespace lc
{

class PropertyHandler final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IInitializeWithStream, IPropertyStore, IPropertyStoreCapabilities,
                                          Microsoft::WRL::FtmBase>
{
public:
    // Unlike thumbnails, properties are read in the process of whoever asks for them, which is Explorer most of the
    // time. A damaged file must not be able to take the desktop with it, so the handler leaves the reading to another
    // one in a process of its own.
    enum class Role
    {
        Handler,
        Reader,
    };

    explicit PropertyHandler(Role role) noexcept : m_role(role) {}

    // IInitializeWithStream
    IFACEMETHODIMP Initialize(IStream* stream, DWORD mode) override;

    // IPropertyStore
    IFACEMETHODIMP GetCount(DWORD* count) override;
    IFACEMETHODIMP GetAt(DWORD index, PROPERTYKEY* key) override;
    IFACEMETHODIMP GetValue(REFPROPERTYKEY key, PROPVARIANT* property) override;
    IFACEMETHODIMP SetValue(REFPROPERTYKEY key, REFPROPVARIANT property) override;
    IFACEMETHODIMP Commit() override;

    // IPropertyStoreCapabilities
    IFACEMETHODIMP IsPropertyWritable(REFPROPERTYKEY key) override;

private:
    const Role m_role;
    wil::critical_section m_lock;
    wil::com_ptr<IPropertyStore> m_properties;
};

} // namespace lc
