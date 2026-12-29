#pragma once

// Windows keeps a part of the setup for every user separately, see Approve(). The Task Scheduler creates this object
// when somebody logs on, with the rights of that user, and after an automatic update. It is not a program because
// those with a console would show their window for a moment.

#include <taskschd.h>

namespace lc
{

class UserSetup final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, ITaskHandler,
                                          Microsoft::WRL::FtmBase>
{
public:
    // Lets "lcctl install" do the work if there is something to do.
    IFACEMETHODIMP Start(IUnknown* services, BSTR data) override;

    // It is done before anybody could ask for these.
    IFACEMETHODIMP Stop(HRESULT* code) override;
    IFACEMETHODIMP Pause() override { return E_NOTIMPL; }
    IFACEMETHODIMP Resume() override { return E_NOTIMPL; }
};

} // namespace lc
