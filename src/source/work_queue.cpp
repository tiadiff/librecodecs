#include "pch.h"

#include "source/work_queue.h"

namespace lc
{
namespace
{

class WorkItem final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IMFAsyncCallback, Microsoft::WRL::FtmBase>
{
public:
    explicit WorkItem(std::function<void()> work) : m_work(std::move(work)) {}

    IFACEMETHODIMP GetParameters(DWORD*, DWORD*) override { return E_NOTIMPL; }

    IFACEMETHODIMP Invoke(IMFAsyncResult*) override
    {
        // The function may hold the last reference to something large; let go of it right away.
        const std::function<void()> work = std::move(m_work);
        work();
        return S_OK;
    }

private:
    std::function<void()> m_work;
};

} // namespace

WorkQueue::WorkQueue()
{
    THROW_IF_FAILED(MFAllocateWorkQueueEx(MF_STANDARD_WORKQUEUE, &m_id));
}

WorkQueue::~WorkQueue()
{
    MFUnlockWorkQueue(m_id);
}

void WorkQueue::Post(std::function<void()> work)
{
    const auto item = Microsoft::WRL::Make<WorkItem>(std::move(work));
    THROW_IF_NULL_ALLOC(item);
    THROW_IF_FAILED(MFPutWorkItem(m_id, item.Get(), nullptr));
}

} // namespace lc
